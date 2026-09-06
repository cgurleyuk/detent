/*
 * The host config protocol: what a frame means.
 *
 * rawhid.c moves frames; this file decides what they do. It is the second front
 * end onto the same seam the console edits through -- config_mutable() followed
 * by config_changed() -- and it deliberately shares that seam rather than
 * growing its own path into the config.
 *
 * It never prints. It runs in the scan loop, and console.c's own comment
 * explains why anything on that path that reaches for printf can stall the
 * board for half a second.
 */

#include "proto.h"

#include "actions.h"
#include "rawhid.h"
#include "storage.h"

#include "pico/unique_id.h"

#include <string.h>

/*
 * One staging buffer for both directions. A read stages a snapshot and serves
 * chunks out of it; a write fills it and APPLY commits it. They cannot overlap,
 * which is a property rather than a limitation -- see the abort rule below.
 */
static uint8_t stage[sizeof(detent_config_t)];
static uint16_t stage_len;    /* declared payload size for this transfer */
static uint32_t stage_crc;    /* computed (read) or declared (write) */
static uint16_t stage_cursor; /* bytes accepted so far, write direction */

static uint8_t state; /* enum proto_state */
static uint8_t last_status;

/*
 * The response in flight. Held rather than rebuilt because the IN endpoint can
 * be busy: the frame is retried on later iterations until it goes, and no new
 * request is read until it has. One request in, exactly one response out --
 * exactly one, not "the most recent one".
 */
static proto_frame_t rsp;
static bool rsp_pending;

/* The unique board ID, cached: pico_get_unique_board_id() does a flash
 * operation, and a per-frame path has no business sharing a stack with one. */
static pico_unique_board_id_t board_id;

/* --- Helpers --------------------------------------------------------------- */

static void abort_transfer(void) {
    state = PROTO_STATE_IDLE;
    stage_len = 0;
    stage_cursor = 0;
    stage_crc = 0;
}

static uint8_t reply(proto_frame_t *r, uint8_t status) {
    r->status = status;
    return status;
}

/* Both flash-writing verbs and APPLY need the same two gates, in the same
 * order, so they answer the same way for the same reason. */
static bool gate_flash(proto_frame_t *r, uint8_t *out) {
    if (!storage_available()) {
        *out = reply(r, PROTO_ERR_STORAGE);
        return false;
    }
    if (!actions_input_idle()) {
        *out = reply(r, PROTO_ERR_BUSY);
        return false;
    }
    return true;
}

static bool arg_slot(const proto_frame_t *req, proto_frame_t *r, uint8_t *slot,
                     uint8_t *out) {
    if (req->arg >= STORAGE_SLOTS) {
        *out = reply(r, PROTO_ERR_ARG);
        return false;
    }
    *slot = (uint8_t)req->arg;
    return true;
}

static void fill_info(proto_frame_t *r) {
    proto_info_t info = {
        .proto_version = PROTO_VERSION,
        .config_version = CONFIG_VERSION,
        .config_size = (uint16_t)sizeof(detent_config_t),
        .frame_size = PROTO_FRAME_SIZE,

        .mode_count = MODE_COUNT,
        .key_count = CONFIG_KEYS,
        .enc_count = ENC_COUNT,
        .macro_slots = MACRO_SLOTS,
        .macro_steps = MACRO_STEPS,
        .slot_count = STORAGE_SLOTS,
        .active_slot = config_slot(),

        .active_mode = actions_mode(),
        .storage_ok = storage_available() ? 1u : 0u,
        .input_idle = actions_input_idle() ? 1u : 0u,
        .xfer_state = state,

        .board_model = BOARD_MODEL,
        .board_caps = (BOARD_HAS_ENC_SW ? PROTO_CAP_ENC_SW : 0u),
    };

    /* Not strncpy: the field is NUL-padded rather than NUL-terminated, and the
     * static_assert in proto.h has already established that the name fits. */
    memcpy(info.board_name, BOARD_NAME, sizeof(BOARD_NAME));

    /* A directory that does not validate means slot 0, which is what
     * config_init() concluded at boot for the same reason. */
    storage_dir_t dir;
    info.boot_slot = storage_read_dir(&dir) ? dir.boot_slot : 0;

    /* Saturating: the count is a symptom, and a host that wrapped it past
     * 65535 has learned everything it needs from "a lot". */
    uint32_t drops = rawhid_dropped();
    info.rx_dropped = drops > 0xFFFFu ? 0xFFFFu : (uint16_t)drops;

    memcpy(info.board_id, board_id.id, sizeof(info.board_id));

    memcpy(r->data, &info, sizeof(info));
    r->len = sizeof(info);
}

static uint8_t do_slot_info(const proto_frame_t *req, proto_frame_t *r) {
    uint8_t slot;
    uint8_t err;
    if (!arg_slot(req, r, &slot, &err)) {
        return err;
    }

    storage_dir_t dir;
    bool have_dir = storage_read_dir(&dir);

    storage_header_t hdr;
    bool valid = storage_slot_info(slot, &hdr);

    proto_slot_t out = {
        .slot = slot,
        .valid = valid ? 1u : 0u,
        .is_boot = (have_dir && dir.boot_slot == slot) ? 1u : 0u,
        .is_active = (config_slot() == slot) ? 1u : 0u,
        .payload_size = valid ? hdr.payload_size : 0u,
        .seq = valid ? hdr.seq : 0u,
    };
    if (have_dir) {
        memcpy(out.name, dir.name[slot], sizeof(out.name));
    }

    memcpy(r->data, &out, sizeof(out));
    r->len = sizeof(out);
    return reply(r, PROTO_OK);
}

/*
 * Stage `src` for reading and answer with its size and CRC.
 *
 * Shared by both read verbs so the only difference between reading the live
 * config and reading a stored slot is which pointer arrives here -- the chunk
 * path, the CRC and the state transition cannot drift apart.
 */
static uint8_t stage_for_read(const detent_config_t *src, proto_frame_t *r) {
    memcpy(stage, src, sizeof(stage));
    stage_len = (uint16_t)sizeof(stage);
    stage_crc = storage_crc32(stage, stage_len);
    stage_cursor = 0;
    state = PROTO_STATE_READING;

    r->arg = stage_len;
    memcpy(r->data, &stage_crc, sizeof(stage_crc));
    r->len = sizeof(stage_crc);
    return reply(r, PROTO_OK);
}

static uint8_t do_read_begin(proto_frame_t *r) {
    return stage_for_read(config_active(), r);
}

/*
 * Read a stored slot without loading it, so a host can edit the profile in slot
 * 2 while the board goes on playing slot 0.
 *
 * storage_slot_peek() reads the payload where it lies in XIP rather than
 * copying it, which is exactly why it exists: the staging buffer is the only
 * 2.2 KB this needs, and it is already here.
 *
 * Both refusals come before the buffer is seized. A read that changes nothing
 * on the device must not be able to destroy a transfer in progress -- the same
 * property do_read_chunk()'s ERR_ARG already has. LOAD aborts before its peek,
 * but LOAD moves the live config and this does not.
 */
static uint8_t do_slot_read_begin(const proto_frame_t *req, proto_frame_t *r) {
    uint8_t slot;
    uint8_t err;
    if (!arg_slot(req, r, &slot, &err)) {
        return err;
    }

    const detent_config_t *src = storage_slot_peek(slot);
    if (!src) {
        return reply(r, PROTO_ERR_SLOT_EMPTY);
    }
    return stage_for_read(src, r);
}

static uint8_t do_read_chunk(const proto_frame_t *req, proto_frame_t *r) {
    if (state != PROTO_STATE_READING) {
        return reply(r, PROTO_ERR_SEQUENCE);
    }
    if (req->arg >= PROTO_CHUNKS) {
        return reply(r, PROTO_ERR_ARG);
    }

    uint16_t off = (uint16_t)(req->arg * PROTO_DATA_SIZE);
    uint16_t n = (uint16_t)(stage_len - off);
    if (n > PROTO_DATA_SIZE) {
        n = PROTO_DATA_SIZE;
    }

    memcpy(r->data, stage + off, n);
    r->arg = req->arg;
    r->len = n;
    return reply(r, PROTO_OK);
}

static uint8_t do_write_begin(const proto_frame_t *req, proto_frame_t *r) {
    if (req->arg != sizeof(detent_config_t)) {
        return reply(r, PROTO_ERR_SIZE);
    }
    if (req->len < sizeof(uint32_t)) {
        return reply(r, PROTO_ERR_ARG);
    }

    memcpy(&stage_crc, req->data, sizeof(stage_crc));
    stage_len = req->arg;
    stage_cursor = 0;
    state = PROTO_STATE_WRITING;
    return reply(r, PROTO_OK);
}

static uint8_t do_write_chunk(const proto_frame_t *req, proto_frame_t *r) {
    if (state != PROTO_STATE_WRITING) {
        return reply(r, PROTO_ERR_SEQUENCE);
    }
    /* Strictly sequential, so the staging buffer can never end up with holes in
     * it that the CRC would then have to be trusted to notice. */
    if (req->arg != (uint16_t)(stage_cursor / PROTO_DATA_SIZE)) {
        return reply(r, PROTO_ERR_SEQUENCE);
    }

    uint16_t want = (uint16_t)(stage_len - stage_cursor);
    if (want > PROTO_DATA_SIZE) {
        want = PROTO_DATA_SIZE;
    }
    if (req->len != want) {
        return reply(r, PROTO_ERR_ARG);
    }

    memcpy(stage + stage_cursor, req->data, want);
    stage_cursor = (uint16_t)(stage_cursor + want);
    if (stage_cursor == stage_len) {
        state = PROTO_STATE_STAGED;
    }

    r->arg = req->arg;
    return reply(r, PROTO_OK);
}

/*
 * The commit. Everything up to here has been staging; this is the first moment
 * the device's behavior can change.
 *
 * Gated on actions_input_idle() as well as validated. The latch in actions.c
 * plus config_changed() already make a reload survivable under a held key, but
 * "survivable" means every held binding is dropped mid-press -- and the config
 * a host is applying may not be the one whose release is owed. Refusing while
 * anything is held costs a host nothing (nobody reconfigures with a finger on a
 * key) and removes the whole class rather than the instances of it we thought
 * of.
 */
static uint8_t do_apply(proto_frame_t *r) {
    if (state != PROTO_STATE_STAGED) {
        return reply(r, PROTO_ERR_SEQUENCE);
    }
    if (!actions_input_idle()) {
        return reply(r, PROTO_ERR_BUSY);
    }
    if (storage_crc32(stage, stage_len) != stage_crc) {
        abort_transfer();
        return reply(r, PROTO_ERR_CRC);
    }

    config_fault_t fault;
    const detent_config_t *cfg = (const detent_config_t *)(const void *)stage;
    if (!config_validate(cfg, &fault)) {
        abort_transfer();
        memcpy(r->data, &fault, sizeof(fault));
        r->len = sizeof(fault);
        return reply(r, PROTO_ERR_INVALID);
    }

    memcpy(config_mutable(), stage, sizeof(*cfg));
    config_changed();
    abort_transfer();
    return reply(r, PROTO_OK);
}

/*
 * Commit the staging buffer to a slot's flash, leaving the live config alone.
 *
 * The write-side twin of do_slot_read_begin(), and deliberately a sibling of
 * do_apply() rather than something layered on it: same staged-ness check, same
 * CRC, same config_validate() reporting the same config_fault_t, so a host
 * cannot get a config into flash that APPLY would have refused. Only the last
 * step differs -- storage_write_slot() instead of a copy over the live config.
 *
 * Not config_save(), which sets active_slot to the slot it wrote. The board
 * going on running exactly what it was running is the entire point of this
 * verb, so claiming the write moved it would be a lie a host then draws.
 *
 * Nothing calls config_changed(), and nothing needs to: the actions layer
 * holds pointers into the *live* config, and not one byte of it moved. That is
 * also why this verb needs no more gating than the flash write itself does --
 * gate_flash()'s actions_input_idle() is here because 50 ms with interrupts off
 * would strand a report, not because a binding might be latched.
 *
 * Refusal order is the contract, and hosts pin it: slot, then staged-ness, then
 * the flash gates, then CRC, then semantics. A failed flash write leaves the
 * buffer staged on purpose -- a retry is then one frame rather than the 42 it
 * took to fill it.
 */
static uint8_t do_slot_write(const proto_frame_t *req, proto_frame_t *r) {
    uint8_t slot;
    uint8_t err;
    if (!arg_slot(req, r, &slot, &err)) {
        return err;
    }
    if (state != PROTO_STATE_STAGED) {
        return reply(r, PROTO_ERR_SEQUENCE);
    }
    if (!gate_flash(r, &err)) {
        return err;
    }
    if (storage_crc32(stage, stage_len) != stage_crc) {
        abort_transfer();
        return reply(r, PROTO_ERR_CRC);
    }

    config_fault_t fault;
    const detent_config_t *cfg = (const detent_config_t *)(const void *)stage;
    if (!config_validate(cfg, &fault)) {
        abort_transfer();
        memcpy(r->data, &fault, sizeof(fault));
        r->len = sizeof(fault);
        return reply(r, PROTO_ERR_INVALID);
    }

    if (!storage_write_slot(slot, cfg)) {
        return reply(r, PROTO_ERR_STORAGE);
    }
    abort_transfer();
    return reply(r, PROTO_OK);
}

static uint8_t do_name(const proto_frame_t *req, proto_frame_t *r) {
    uint8_t slot;
    uint8_t err;
    if (!arg_slot(req, r, &slot, &err)) {
        return err;
    }
    if (!gate_flash(r, &err)) {
        return err;
    }

    /* One byte longer than the field and zeroed, so a name that fills it
     * completely still arrives at storage_set_name() NUL-terminated. */
    char name[STORAGE_NAME_LEN + 1] = { 0 };
    uint16_t n = req->len < STORAGE_NAME_LEN ? req->len : STORAGE_NAME_LEN;
    memcpy(name, req->data, n);

    return reply(r, storage_set_name(slot, name) ? PROTO_OK : PROTO_ERR_STORAGE);
}

/* --- Dispatch -------------------------------------------------------------- */

static void handle(const proto_frame_t *req, proto_frame_t *r) {
    memset(r, 0, sizeof(*r));
    r->cmd = req->cmd;
    r->seq = req->seq;

    /* Reserved header bits are refused rather than ignored. A field that is
     * merely ignored gets used by a future host and silently means nothing on
     * an old device; refusing now is what keeps the option open. */
    if (req->flags != 0) {
        last_status = reply(r, PROTO_ERR_FLAGS);
        return;
    }

    uint8_t slot;
    uint8_t err;

    switch (req->cmd) {
    case PROTO_CMD_HELLO:
        /* Unconditional reset: this is the primitive a host resyncs with when
         * it has lost track, so it can never be the thing that fails. */
        abort_transfer();
        fill_info(r);
        last_status = reply(r, PROTO_OK);
        return;

    case PROTO_CMD_STATUS:
        fill_info(r);
        last_status = reply(r, PROTO_OK);
        return;

    case PROTO_CMD_SLOT_INFO:
        last_status = do_slot_info(req, r);
        return;

    case PROTO_CMD_ABORT:
        abort_transfer();
        last_status = reply(r, PROTO_OK);
        return;

    case PROTO_CMD_READ_BEGIN:
        last_status = do_read_begin(r);
        return;

    case PROTO_CMD_SLOT_READ_BEGIN:
        last_status = do_slot_read_begin(req, r);
        return;

    case PROTO_CMD_SLOT_WRITE:
        last_status = do_slot_write(req, r);
        return;

    case PROTO_CMD_READ_CHUNK:
        last_status = do_read_chunk(req, r);
        return;

    case PROTO_CMD_WRITE_BEGIN:
        last_status = do_write_begin(req, r);
        return;

    case PROTO_CMD_WRITE_CHUNK:
        last_status = do_write_chunk(req, r);
        return;

    case PROTO_CMD_APPLY:
        last_status = do_apply(r);
        return;

    case PROTO_CMD_DEFAULTS:
        if (!actions_input_idle()) {
            last_status = reply(r, PROTO_ERR_BUSY);
            return;
        }
        abort_transfer();
        config_defaults();
        last_status = reply(r, PROTO_OK);
        return;

    case PROTO_CMD_LOAD:
        if (!arg_slot(req, r, &slot, &err)) {
            last_status = err;
            return;
        }
        if (!actions_input_idle()) {
            last_status = reply(r, PROTO_ERR_BUSY);
            return;
        }
        abort_transfer();
        /* config_load() refuses a slot that is empty, corrupt, or valid but
         * nonsense, and leaves the live config alone in all three cases. */
        last_status = reply(r, config_load(slot) ? PROTO_OK : PROTO_ERR_SLOT_EMPTY);
        return;

    case PROTO_CMD_SAVE:
        if (!arg_slot(req, r, &slot, &err) || !gate_flash(r, &err)) {
            last_status = err;
            return;
        }
        last_status = reply(r, config_save(slot) ? PROTO_OK : PROTO_ERR_STORAGE);
        return;

    case PROTO_CMD_USE:
        if (!arg_slot(req, r, &slot, &err) || !gate_flash(r, &err)) {
            last_status = err;
            return;
        }
        abort_transfer();
        /* Loads and then points the boot slot at it; a failure to load reads as
         * an empty slot, which is the same distinction config_use() draws. */
        last_status = reply(r, config_use(slot) ? PROTO_OK : PROTO_ERR_SLOT_EMPTY);
        return;

    case PROTO_CMD_ERASE:
        if (!arg_slot(req, r, &slot, &err) || !gate_flash(r, &err)) {
            last_status = err;
            return;
        }
        last_status = reply(r, storage_erase_slot(slot) ? PROTO_OK : PROTO_ERR_STORAGE);
        return;

    case PROTO_CMD_NAME:
        last_status = do_name(req, r);
        return;

    default:
        last_status = reply(r, PROTO_ERR_CMD);
        return;
    }
}

/* --- Task ------------------------------------------------------------------ */

void proto_init(void) {
    abort_transfer();
    last_status = PROTO_OK;
    rsp_pending = false;
    pico_get_unique_board_id(&board_id);
}

void proto_task(void) {
    /*
     * There is deliberately no "the host went away, reset the transfer" check
     * here, and the transfer state is never touched except in response to a
     * request. An earlier version reset on a mount transition, which cost a day:
     * it asked rawhid_mounted(), that was tud_hid_n_ready(), and that goes false
     * while a report is in flight -- so every response looked like a
     * disconnection and raced the next request for the transfer state. Reads
     * failed with ERR_SEQUENCE somewhere around the second chunk, differently
     * each run.
     *
     * The check was never needed. A replug costs nothing, because nothing is
     * applied before APPLY, and HELLO resets unconditionally and is the first
     * thing any host sends. A host that skips it and resumes mid-transfer gets
     * ERR_SEQUENCE, which is exactly right. Keeping state purely request-driven
     * is worth more than guessing at who is on the other end.
     */
    if (rsp_pending) {
        rsp_pending = !rawhid_send(&rsp);
        return;
    }

    proto_frame_t req;
    if (!rawhid_recv(&req)) {
        return;
    }
    handle(&req, &rsp);
    rsp_pending = !rawhid_send(&rsp);
}

uint8_t proto_state(void) {
    return state;
}

uint8_t proto_last_status(void) {
    return last_status;
}

uint32_t proto_received(void) {
    return rawhid_received();
}

uint32_t proto_dropped(void) {
    return rawhid_dropped();
}
