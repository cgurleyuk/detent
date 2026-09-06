/*
 * The host config protocol: read and write the config over the wire.
 *
 * This is the third wire-format header, after config.h and storage.h, and it
 * follows the same rules for the same reason -- the desktop app and the test
 * harness parse these bytes, so a host compiler must build this file verbatim:
 *   - No SDK or TinyUSB includes.
 *   - POD, naturally aligned, no bitfields, no enum-typed members, and never
 *     __attribute__((packed)).
 *   - Little-endian, inherited from config.h rather than byte-swapped.
 *
 * Transport is a second HID interface (usb_descriptors.c, interface 6) with a
 * vendor usage page and an interrupt IN/OUT pair: 64-byte reports, no report
 * ID. A vendor page rather than a second collection on the keyboard interface,
 * because Windows and macOS refuse user-mode access to keyboard and mouse
 * top-level collections -- the config interface has to be something the OS has
 * no opinion about. That also gets it a real OUT endpoint, so host-to-device
 * traffic is not squeezed through control-pipe SET_REPORT.
 *
 * Shape: strictly host-driven request/response. One request frame in, exactly
 * one response frame out, and no unsolicited device frames ever. So the IN
 * endpoint is silent unless someone asked a question, and there is no race
 * between a response and an event to reason about. Commands 0x80..0xFF are
 * reserved for a future device-originated direction -- step 7 will want key
 * events pushed to the app -- and nothing emits them today.
 *
 * Timing: SAVE, USE, ERASE and NAME each stall the device for roughly 50 ms
 * with interrupts off (one flash erase plus one program), and no response can
 * go out during that. A host must allow at least a second for those four; a
 * short timeout is fine for everything else.
 */

#ifndef DETENT_PROTO_H
#define DETENT_PROTO_H

#include "config.h"
#include "storage.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bumped when a frame field changes meaning or a verb's arguments move.
 * Appending a command does not need a bump: a host learns what it is talking to
 * from PROTO_CMD_HELLO and refuses what it does not understand. */
#define PROTO_VERSION 1

/* One frame is exactly one full-speed interrupt packet. */
#define PROTO_FRAME_SIZE 64
#define PROTO_HEADER_SIZE 8
#define PROTO_DATA_SIZE (PROTO_FRAME_SIZE - PROTO_HEADER_SIZE) /* 56 */

/* Chunks needed to move one config: 41 today, 40 full plus a 24-byte tail.
 * Computed rather than written down, so it tracks sizeof(detent_config_t). */
#define PROTO_CHUNKS \
    ((uint16_t)((sizeof(detent_config_t) + PROTO_DATA_SIZE - 1) / PROTO_DATA_SIZE))

/* --- Commands -------------------------------------------------------------- */

/*
 * Wire values: never renumber, only append. Grouped by phase so a hex dump of a
 * session reads as a story -- 0x0- session, 0x1- read, 0x2- write, 0x3- slots.
 */
enum proto_cmd {
    /* Identify, and abandon any transfer in progress. Always succeeds; this is
     * the host's resync primitive after a timeout or a reopened device, and the
     * first thing any host should send. Reply data[] is a proto_info_t. */
    PROTO_CMD_HELLO = 0x01,

    /* The same proto_info_t, without the reset. */
    PROTO_CMD_STATUS = 0x02,

    /* Snapshot the active config into the device's staging buffer. Reply:
     * arg = byte count, data[0..4) = CRC-32 of the snapshot. */
    PROTO_CMD_READ_BEGIN = 0x10,

    /* arg = chunk index, 0..PROTO_CHUNKS-1. Any order, and repeatable: it is a
     * frozen snapshot, so a retry costs nothing and changes nothing. Reply:
     * arg = the echoed index, len = bytes, data[] = the bytes. */
    PROTO_CMD_READ_CHUNK = 0x11,

    /* arg = byte count, which must equal sizeof(detent_config_t).
     * data[0..4) = CRC-32 of the payload the host is about to send. */
    PROTO_CMD_WRITE_BEGIN = 0x20,

    /* arg = chunk index, which must equal the device's cursor -- strictly
     * sequential, so the staging buffer can never hold a config with holes in
     * it. len must be PROTO_DATA_SIZE except on the final chunk. */
    PROTO_CMD_WRITE_CHUNK = 0x21,

    /* Commit: verify the CRC, run config_validate(), and only then copy into
     * the live config. Nothing before this point has touched device behavior.
     * RAM only -- nothing is persisted until PROTO_CMD_SAVE. */
    PROTO_CMD_APPLY = 0x22,

    /* Discard any transfer in progress. Never fails. */
    PROTO_CMD_ABORT = 0x23,

    /* Reload the compiled defaults into the live config. RAM only. */
    PROTO_CMD_DEFAULTS = 0x24,

    /* arg = slot. Persist the live config. Flash write. */
    PROTO_CMD_SAVE = 0x30,

    /* arg = slot. Reply data[] is a proto_slot_t. One slot per frame rather
     * than all of them at once: four do not fit in 56 bytes, and per-slot
     * survives STORAGE_SLOTS growing. */
    PROTO_CMD_SLOT_INFO = 0x31,

    /* arg = slot. Load a slot into the live config. No flash write. */
    PROTO_CMD_LOAD = 0x32,

    /* arg = slot. Load it and make it the one that boots. Flash write. */
    PROTO_CMD_USE = 0x33,

    /* arg = slot. Flash write. */
    PROTO_CMD_ERASE = 0x34,

    /* arg = slot, data[0..STORAGE_NAME_LEN) = NUL-padded label. Flash write. */
    PROTO_CMD_NAME = 0x35,

    /* arg = slot. Snapshot a *stored* slot into the staging buffer, without
     * loading it over the live config. READ_CHUNK drains it exactly as it
     * drains a READ_BEGIN, and nothing about what the board is running moves.
     * Reply: arg = byte count, data[0..4) = CRC-32 of the snapshot.
     *
     * Reads flash where it lies through XIP, so despite the name this is not a
     * flash *write* and carries none of their timing -- a host can use a short
     * timeout. Unlike every other buffer-seizing verb it refuses before it
     * seizes: a bad slot or an empty one leaves a transfer in progress alone,
     * because a read that changes nothing must not cost a host the chunks it
     * already has. */
    PROTO_CMD_SLOT_READ_BEGIN = 0x36,

    /* arg = slot. Commit the staging buffer straight to a slot's flash: the
     * write-side twin of SLOT_READ_BEGIN, and an alternative to APPLY rather
     * than a step after it. Same CRC check and same config_validate(), so a
     * refusal costs exactly what APPLY's does; the difference is where the
     * bytes land. The live config, the active slot and the boot slot all stay
     * where they are -- which is what lets a host edit a profile the board is
     * not running, and why this is not SAVE (config_save() moves active_slot
     * to the slot it wrote). Flash write. */
    PROTO_CMD_SLOT_WRITE = 0x37,
};

/* --- Status ---------------------------------------------------------------- */

enum proto_status {
    PROTO_OK = 0x00,
    PROTO_ERR_CMD = 0x01,      /* unknown command */
    PROTO_ERR_SEQUENCE = 0x02, /* the right verb at the wrong moment */
    PROTO_ERR_ARG = 0x03,      /* bad slot, chunk index or length */
    PROTO_ERR_SIZE = 0x04,     /* declared size is not sizeof(detent_config_t) */
    PROTO_ERR_CRC = 0x05,      /* the staged bytes do not match the declared CRC */
    PROTO_ERR_INVALID = 0x06,  /* config_validate() said no; data[] is a
                                * config_fault_t naming the offending byte */
    PROTO_ERR_BUSY = 0x07,     /* a key is held, a shaft switch is down, or a
                                * macro is playing */
    PROTO_ERR_STORAGE = 0x08,  /* the region is unusable, or the write failed */
    PROTO_ERR_SLOT_EMPTY = 0x09, /* nothing this firmware can use in that slot */
    PROTO_ERR_FLAGS = 0x0A,      /* a reserved header field was not zero */
};

/* --- The frame ------------------------------------------------------------- */

/*
 * Exactly one USB interrupt packet. The header is 8 bytes rather than 4 so that
 * every field is naturally aligned, so `len` can state the short final chunk
 * instead of the host inferring it, and so there is room to grow without moving
 * data[].
 *
 * `seq` is echoed unchanged in the response. It exists because a host that
 * times out and retries would otherwise have no way to tell this answer from
 * the previous one -- and every bug of that shape presents as data corruption,
 * which is a miserable thing to debug through a USB cable.
 */
typedef struct {
    uint8_t cmd;    /* enum proto_cmd */
    uint8_t seq;    /* the host's choice; echoed */
    uint8_t status; /* enum proto_status; zero and ignored in a request */
    uint8_t flags;  /* reserved, must be zero -- non-zero earns PROTO_ERR_FLAGS */
    uint16_t arg;   /* chunk index, slot, or byte count */
    uint16_t len;   /* valid bytes in data[] */
    uint8_t data[PROTO_DATA_SIZE];
} proto_frame_t;

/* --- Payloads -------------------------------------------------------------- */

/*
 * The answer to HELLO and to STATUS: everything a host needs to decide whether
 * it can talk to this board at all, plus the live state it would otherwise have
 * to guess at. One struct for both verbs, so a host needs one decoder.
 */
typedef struct {
    uint16_t proto_version;  /* PROTO_VERSION */
    uint16_t config_version; /* CONFIG_VERSION */
    uint16_t config_size;    /* sizeof(detent_config_t) */
    uint16_t frame_size;     /* PROTO_FRAME_SIZE */

    uint8_t mode_count;  /* MODE_COUNT */
    uint8_t key_count;   /* CONFIG_KEYS */
    uint8_t enc_count;   /* ENC_COUNT */
    uint8_t macro_slots; /* MACRO_SLOTS */
    uint8_t macro_steps; /* MACRO_STEPS */
    uint8_t slot_count;  /* STORAGE_SLOTS */
    uint8_t boot_slot;   /* which slot loads at power-on */
    uint8_t active_slot; /* CONFIG_SLOT_NONE = running the compiled defaults */

    uint8_t active_mode; /* the binding layer in force right now */
    uint8_t storage_ok;  /* 0 = the image reaches into the config region, and
                          * every flash verb will refuse */
    uint8_t input_idle;  /* 0 = a key is held, a shaft switch is down or a macro
                          * is playing; the flash verbs and APPLY will refuse */
    uint8_t xfer_state;  /* enum proto_state */

    uint16_t rx_dropped; /* frames lost to a full receive ring, saturating.
                          * Non-zero means a host sent without waiting. */
    uint16_t reserved;

    uint8_t board_id[8]; /* the flash unique ID, so two boards on one machine
                          * can be told apart. Same bytes as the CDC serial. */

    /*
     * Which board, and what is actually populated on it -- appended after
     * board_id rather than folded into `reserved`, so a host built against the
     * older layout reads every field it knew at the offset it knew it at. That
     * is also why this costs no PROTO_VERSION bump: nothing moved and nothing
     * changed meaning.
     *
     * The counts above say how many inputs the config has *room* for; these say
     * which of them exist. The distinction is the whole point: the config keeps
     * its enc_sw table on every board, and a host that draws a shaft switch
     * because ENC_COUNT is 2 draws a control nobody can press.
     */
    uint8_t board_model;  /* BOARD_MODEL */
    uint8_t board_caps;   /* PROTO_CAP_* bits */
    uint8_t board_name[16]; /* BOARD_NAME, NUL-padded, for a host to display */
} proto_info_t;

/*
 * proto_info_t.board_caps: which optional inputs this board actually has.
 * A bitfield rather than a byte each, because every one of these is a yes/no
 * about hardware and there will be more of them. Never renumber, only append;
 * an unset bit means "not present", so a host that does not know a bit simply
 * does not offer the feature.
 */
#define PROTO_CAP_ENC_SW 0x01u /* the encoders have shaft switches */

typedef struct {
    uint8_t slot;
    uint8_t valid; /* 1 = holds a config this firmware can use */
    uint8_t is_boot;
    uint8_t is_active;
    uint16_t payload_size;
    uint16_t reserved;
    uint32_t seq; /* storage_header_t.seq: writes since the slot was fresh */
    char name[STORAGE_NAME_LEN]; /* NUL-padded; all zero means unnamed */
} proto_slot_t;

/* --- Transfer state -------------------------------------------------------- */

/*
 * One staging buffer serves both directions, so a read and a write cannot be in
 * flight at once. Two rules cover every collision:
 *
 *   - A BEGIN verb always seizes the buffer, abandoning whatever was in it. So
 *     a READ_BEGIN in the middle of a write silently ends that write, and the
 *     next WRITE_CHUNK earns PROTO_ERR_SEQUENCE.
 *   - A continuation verb (READ_CHUNK, WRITE_CHUNK, APPLY) at a moment that
 *     does not fit earns PROTO_ERR_SEQUENCE and changes nothing, so one stray
 *     frame does not cost a host the 41 chunks it already sent.
 *
 * Neither case can leave anything half-done, because nothing outside APPLY
 * touches the live config. HELLO resets the state unconditionally and is how a
 * host that has lost track gets back to a known place.
 */
enum proto_state {
    PROTO_STATE_IDLE = 0,
    PROTO_STATE_READING = 1, /* a snapshot is staged; chunks may be fetched */
    PROTO_STATE_WRITING = 2, /* chunks are arriving; the cursor is short of the
                              * declared size */
    PROTO_STATE_STAGED = 3,  /* every chunk arrived; APPLY is now legal */
};

/* --- Firmware API (not wire format) ---------------------------------------- */

void proto_init(void);

/* Handle at most one request, and never print -- this runs in the scan loop.
 * Call every main-loop iteration. */
void proto_task(void);

/* For the console's `s`. */
uint8_t proto_state(void);
uint8_t proto_last_status(void);
uint32_t proto_received(void);
uint32_t proto_dropped(void);

/* --- Layout guarantees ----------------------------------------------------- */

static_assert(sizeof(proto_frame_t) == PROTO_FRAME_SIZE, "a frame is one packet");
static_assert(offsetof(proto_frame_t, arg) == 4, "arg offset is wire format");
static_assert(offsetof(proto_frame_t, len) == 6, "len offset is wire format");
static_assert(offsetof(proto_frame_t, data) == PROTO_HEADER_SIZE,
              "data offset is wire format");

static_assert(sizeof(proto_info_t) == 50, "proto_info_t is wire format");
static_assert(offsetof(proto_info_t, board_id) == 24, "board_id offset is wire format");
/* Every field a PROTO_VERSION 1 host knew keeps the offset it knew it at; the
 * board description is strictly appended past board_id. */
static_assert(offsetof(proto_info_t, board_model) == 32,
              "the board description is appended, never inserted");
static_assert(sizeof(proto_info_t) <= PROTO_DATA_SIZE, "info must fit one frame");
static_assert(sizeof(BOARD_NAME) <= sizeof(((proto_info_t *)0)->board_name),
              "BOARD_NAME must fit the wire field");

static_assert(sizeof(proto_slot_t) == 28, "proto_slot_t is wire format");
static_assert(sizeof(proto_slot_t) <= PROTO_DATA_SIZE, "slot info must fit one frame");
static_assert(sizeof(config_fault_t) <= PROTO_DATA_SIZE, "a fault must fit one frame");

/* `arg` carries a byte count for the BEGIN verbs and a chunk index everywhere
 * else; both must fit 16 bits, and every payload byte must be reachable. */
static_assert(sizeof(detent_config_t) <= 0xFFFFu, "arg carries the payload size");
static_assert((uint32_t)PROTO_CHUNKS * PROTO_DATA_SIZE >= sizeof(detent_config_t),
              "the chunk count must cover the payload");

#endif /* DETENT_PROTO_H */
