/*
 * Emit every wire constant the firmware defines, as JSON on stdout.
 *
 * Why this exists: config.h, storage.h, proto.h and usb_ids.h describe bytes
 * that non-C clients have to agree with -- scripts/detent_proto.py today, the
 * desktop app next. Those clients used to hand-copy the numbers, and the copy
 * was only partly self-checking: PROTO_CMD_HELLO reports the protocol version,
 * config version, config size and frame size, so a mismatch in those four is
 * caught at handshake time. Nothing reports a *field offset*. A rearrangement
 * inside detent_config_t that happened to preserve sizeof would pass the
 * handshake and then read and write the wrong bytes, silently.
 *
 * So the numbers come from the compiler instead: this program includes the real
 * headers and prints sizeof and offsetof. It cannot disagree with the firmware,
 * because it is compiled from the same declarations the firmware is.
 *
 * This is exactly the "host tool" those four headers were kept SDK-free for.
 * Build it with any host compiler; it links nothing.
 *
 *   cc -I../firmware/src -o gen_constants gen_constants.c && ./gen_constants
 *
 * The output is committed as constants.json so that clients work on a machine
 * with no C toolchain, and scripts/check.sh regenerates and diffs it. That diff
 * is the entire point -- without it, a committed artifact is just one more thing
 * to forget to update. Which is also why nothing here varies between runs: no
 * timestamp, no path, no compiler version. Same headers in, same bytes out.
 */

#include "config.h"
#include "proto.h"
#include "storage.h"
#include "usb_ids.h"

#include <stddef.h>
#include <stdio.h>

/* Whether the next item needs a leading comma. JSON forbids a trailing one, and
 * tracking it here keeps every emitter below a single line at its call site. */
static int pending;

static void field(int indent, const char *name, unsigned long long value)
{
    if (pending) {
        printf(",\n");
    }
    printf("%*s\"%s\": %llu", indent, "", name, value);
    pending = 1;
}

static void field_str(int indent, const char *name, const char *value)
{
    if (pending) {
        printf(",\n");
    }
    printf("%*s\"%s\": \"%s\"", indent, "", name, value);
    pending = 1;
}

static void group_open(int indent, const char *name)
{
    if (pending) {
        printf(",\n");
    }
    printf("%*s\"%s\": {\n", indent, "", name);
    pending = 0;
}

static void group_close(int indent)
{
    printf("\n%*s}", indent, "");
    pending = 1;
}

/* Emit a constant under its own C name, so the JSON key cannot drift from the
 * macro it came from. Clients then look up the name they would have typed. */
#define NUM(indent, macro) field((indent), #macro, (unsigned long long)(macro))

/* Offsets and sizes have no macro name of their own, so they get an explicit
 * key. OFF_* matches what scripts/detent_proto.py already called them. */
#define OFF(indent, key, type, member) \
    field((indent), (key), (unsigned long long)offsetof(type, member))
#define SIZEOF(indent, key, type) field((indent), (key), (unsigned long long)sizeof(type))
#define MEMBER_SIZE(indent, key, type, member) \
    field((indent), (key), (unsigned long long)sizeof(((type *)0)->member))

int main(void)
{
    printf("{\n");
    pending = 0;

    field_str(2, "generated_by", "protocol/gen_constants.c");
    field_str(2, "do_not_edit",
              "regenerate with scripts/check.sh; it diffs this file and fails on drift");

    /* --- USB identity ----------------------------------------------------- */

    group_open(2, "usb");
    NUM(4, USBD_VID);
    NUM(4, USBD_PID);
    NUM(4, USBD_RAWHID_USAGE_PAGE);
    NUM(4, USBD_RAWHID_USAGE);
    NUM(4, USBD_ITF_CDC);
    NUM(4, USBD_ITF_HID);
    NUM(4, USBD_ITF_RPI_RESET);
    NUM(4, USBD_ITF_MIDI);
    NUM(4, USBD_ITF_MIDI_MS);
    NUM(4, USBD_ITF_RAWHID);
    NUM(4, USBD_ITF_MAX);
    group_close(2);

    /* --- The board -------------------------------------------------------- */

    /*
     * Which board this file describes, and what is populated on it.
     *
     * Every other group here is board-independent wire *vocabulary*; this one
     * and the geometry under "config" are not -- CONFIG_KEYS and ENC_COUNT come
     * from board_pins.h and size the binding tables, so a board with different
     * geometry produces a different config layout and needs its own constants
     * file. Naming the board here is what makes that legible instead of a
     * silent mismatch. See protocol/README.md.
     *
     * A client should still take board_model and board_caps from PROTO_CMD_HELLO
     * rather than from this file: the file says what the app was built against,
     * the handshake says what is on the end of the cable.
     */
    group_open(2, "board");
    NUM(4, BOARD_MODEL);
    field_str(4, "BOARD_NAME", BOARD_NAME);
    NUM(4, BOARD_HAS_ENC_SW);
    /* The vocabulary, so a client can name a model it is not built against. */
    NUM(4, BOARD_MODEL_DETENT_REV_A);
    group_close(2);

    /* --- The protocol ----------------------------------------------------- */

    group_open(2, "proto");
    NUM(4, PROTO_VERSION);
    NUM(4, PROTO_CAP_ENC_SW);
    NUM(4, PROTO_FRAME_SIZE);
    NUM(4, PROTO_HEADER_SIZE);
    NUM(4, PROTO_DATA_SIZE);
    NUM(4, PROTO_CHUNKS);
    SIZEOF(4, "SIZEOF_FRAME", proto_frame_t);
    SIZEOF(4, "SIZEOF_INFO", proto_info_t);
    SIZEOF(4, "SIZEOF_SLOT", proto_slot_t);

    group_open(4, "frame");
    OFF(6, "cmd", proto_frame_t, cmd);
    OFF(6, "seq", proto_frame_t, seq);
    OFF(6, "status", proto_frame_t, status);
    OFF(6, "flags", proto_frame_t, flags);
    OFF(6, "arg", proto_frame_t, arg);
    OFF(6, "len", proto_frame_t, len);
    OFF(6, "data", proto_frame_t, data);
    group_close(4);

    /* Every field, so a client can decode the handshake without a hand-written
     * struct format string that nothing checks. */
    group_open(4, "info");
    OFF(6, "proto_version", proto_info_t, proto_version);
    OFF(6, "config_version", proto_info_t, config_version);
    OFF(6, "config_size", proto_info_t, config_size);
    OFF(6, "frame_size", proto_info_t, frame_size);
    OFF(6, "mode_count", proto_info_t, mode_count);
    OFF(6, "key_count", proto_info_t, key_count);
    OFF(6, "enc_count", proto_info_t, enc_count);
    OFF(6, "macro_slots", proto_info_t, macro_slots);
    OFF(6, "macro_steps", proto_info_t, macro_steps);
    OFF(6, "slot_count", proto_info_t, slot_count);
    OFF(6, "boot_slot", proto_info_t, boot_slot);
    OFF(6, "active_slot", proto_info_t, active_slot);
    OFF(6, "active_mode", proto_info_t, active_mode);
    OFF(6, "storage_ok", proto_info_t, storage_ok);
    OFF(6, "input_idle", proto_info_t, input_idle);
    OFF(6, "xfer_state", proto_info_t, xfer_state);
    OFF(6, "rx_dropped", proto_info_t, rx_dropped);
    OFF(6, "reserved", proto_info_t, reserved);
    OFF(6, "board_id", proto_info_t, board_id);
    MEMBER_SIZE(6, "board_id_len", proto_info_t, board_id);
    OFF(6, "board_model", proto_info_t, board_model);
    OFF(6, "board_caps", proto_info_t, board_caps);
    OFF(6, "board_name", proto_info_t, board_name);
    MEMBER_SIZE(6, "board_name_len", proto_info_t, board_name);
    group_close(4);

    group_open(4, "slot");
    OFF(6, "slot", proto_slot_t, slot);
    OFF(6, "valid", proto_slot_t, valid);
    OFF(6, "is_boot", proto_slot_t, is_boot);
    OFF(6, "is_active", proto_slot_t, is_active);
    OFF(6, "payload_size", proto_slot_t, payload_size);
    OFF(6, "reserved", proto_slot_t, reserved);
    OFF(6, "seq", proto_slot_t, seq);
    OFF(6, "name", proto_slot_t, name);
    MEMBER_SIZE(6, "name_len", proto_slot_t, name);
    group_close(4);
    group_close(2);

    /* --- The config payload ----------------------------------------------- */

    group_open(2, "config");
    NUM(4, CONFIG_MAGIC);
    NUM(4, CONFIG_VERSION);
    NUM(4, CONFIG_KEYS);
    NUM(4, MATRIX_ROWS);
    NUM(4, MATRIX_COLS);
    NUM(4, ENC_COUNT);
    NUM(4, MODE_COUNT);
    NUM(4, MODE_HID);
    NUM(4, MODE_MIDI);
    NUM(4, MODE_CYCLE);
    NUM(4, SLOT_NEXT);
    NUM(4, SLOT_PREV);
    NUM(4, MACRO_SLOTS);
    NUM(4, MACRO_STEPS);
    NUM(4, CONFIG_SLOT_NONE);
    NUM(4, CONFIG_MACRO_DELAY_MAX_MS);
    SIZEOF(4, "CONFIG_SIZE", detent_config_t);
    SIZEOF(4, "SIZEOF_ACTION", action_t);
    SIZEOF(4, "SIZEOF_MACRO_STEP", macro_step_t);
    SIZEOF(4, "SIZEOF_FAULT", config_fault_t);
    MEMBER_SIZE(4, "RESERVED_LEN", detent_config_t, reserved);

    group_open(4, "offsets");
    OFF(6, "OFF_MAGIC", detent_config_t, magic);
    OFF(6, "OFF_VERSION", detent_config_t, version);
    OFF(6, "OFF_SIZE", detent_config_t, size);
    OFF(6, "OFF_KEY", detent_config_t, key);
    OFF(6, "OFF_ENC_CW", detent_config_t, enc_cw);
    OFF(6, "OFF_ENC_CCW", detent_config_t, enc_ccw);
    OFF(6, "OFF_ENC_SW", detent_config_t, enc_sw);
    OFF(6, "OFF_DEFAULT_MODE", detent_config_t, default_mode);
    OFF(6, "OFF_MIDI_CHANNEL", detent_config_t, midi_channel);
    OFF(6, "OFF_MIDI_VELOCITY", detent_config_t, midi_velocity);
    OFF(6, "OFF_MIDI_CC_RELATIVE", detent_config_t, midi_cc_relative);
    OFF(6, "OFF_RESERVED", detent_config_t, reserved);
    OFF(6, "OFF_MACRO", detent_config_t, macro);
    group_close(4);

    group_open(4, "fault");
    OFF(6, "code", config_fault_t, code);
    OFF(6, "offset", config_fault_t, offset);
    group_close(4);
    group_close(2);

    /* --- Flash storage ---------------------------------------------------- */

    group_open(2, "storage");
    NUM(4, STORAGE_MAGIC);
    NUM(4, STORAGE_VERSION);
    NUM(4, STORAGE_SLOTS);
    NUM(4, STORAGE_NAME_LEN);
    NUM(4, STORAGE_SECTOR_SIZE);
    NUM(4, STORAGE_REGION_SECTORS);
    NUM(4, STORAGE_REGION_SIZE);
    NUM(4, STORAGE_DIR_CRC_FROM);
    SIZEOF(4, "SIZEOF_HEADER", storage_header_t);
    SIZEOF(4, "SIZEOF_DIR", storage_dir_t);

    group_open(4, "header");
    OFF(6, "magic", storage_header_t, magic);
    OFF(6, "version", storage_header_t, version);
    OFF(6, "payload_size", storage_header_t, payload_size);
    OFF(6, "payload_crc", storage_header_t, payload_crc);
    OFF(6, "seq", storage_header_t, seq);
    group_close(4);

    group_open(4, "dir");
    OFF(6, "magic", storage_dir_t, magic);
    OFF(6, "version", storage_dir_t, version);
    OFF(6, "size", storage_dir_t, size);
    OFF(6, "crc", storage_dir_t, crc);
    OFF(6, "seq", storage_dir_t, seq);
    OFF(6, "boot_slot", storage_dir_t, boot_slot);
    OFF(6, "slot_count", storage_dir_t, slot_count);
    OFF(6, "reserved", storage_dir_t, reserved);
    OFF(6, "name", storage_dir_t, name);
    group_close(4);
    group_close(2);

    /* --- Enumerations ------------------------------------------------------ */

    /*
     * Wire values, all of them "never renumber, only append". A client that
     * hand-copies these gets a working handshake and wrong behavior, which is
     * the worst failure mode available, so they are generated too.
     */
    group_open(2, "enums");

    group_open(4, "proto_cmd");
    NUM(6, PROTO_CMD_HELLO);
    NUM(6, PROTO_CMD_STATUS);
    NUM(6, PROTO_CMD_READ_BEGIN);
    NUM(6, PROTO_CMD_READ_CHUNK);
    NUM(6, PROTO_CMD_WRITE_BEGIN);
    NUM(6, PROTO_CMD_WRITE_CHUNK);
    NUM(6, PROTO_CMD_APPLY);
    NUM(6, PROTO_CMD_ABORT);
    NUM(6, PROTO_CMD_DEFAULTS);
    NUM(6, PROTO_CMD_SAVE);
    NUM(6, PROTO_CMD_SLOT_INFO);
    NUM(6, PROTO_CMD_LOAD);
    NUM(6, PROTO_CMD_USE);
    NUM(6, PROTO_CMD_ERASE);
    NUM(6, PROTO_CMD_NAME);
    NUM(6, PROTO_CMD_SLOT_READ_BEGIN);
    NUM(6, PROTO_CMD_SLOT_WRITE);
    group_close(4);

    group_open(4, "proto_status");
    NUM(6, PROTO_OK);
    NUM(6, PROTO_ERR_CMD);
    NUM(6, PROTO_ERR_SEQUENCE);
    NUM(6, PROTO_ERR_ARG);
    NUM(6, PROTO_ERR_SIZE);
    NUM(6, PROTO_ERR_CRC);
    NUM(6, PROTO_ERR_INVALID);
    NUM(6, PROTO_ERR_BUSY);
    NUM(6, PROTO_ERR_STORAGE);
    NUM(6, PROTO_ERR_SLOT_EMPTY);
    NUM(6, PROTO_ERR_FLAGS);
    group_close(4);

    group_open(4, "proto_state");
    NUM(6, PROTO_STATE_IDLE);
    NUM(6, PROTO_STATE_READING);
    NUM(6, PROTO_STATE_WRITING);
    NUM(6, PROTO_STATE_STAGED);
    group_close(4);

    group_open(4, "action_type");
    NUM(6, ACTION_NONE);
    NUM(6, ACTION_KEY);
    NUM(6, ACTION_CONSUMER);
    NUM(6, ACTION_MACRO);
    NUM(6, ACTION_MIDI_NOTE);
    NUM(6, ACTION_MIDI_CC);
    NUM(6, ACTION_MODE);
    NUM(6, ACTION_SLOT);
    group_close(4);

    group_open(4, "macro_op");
    NUM(6, MACRO_END);
    NUM(6, MACRO_PRESS);
    NUM(6, MACRO_RELEASE);
    NUM(6, MACRO_TAP);
    NUM(6, MACRO_DELAY);
    NUM(6, MACRO_CONSUMER);
    group_close(4);

    group_open(4, "config_fault_code");
    NUM(6, CONFIG_FAULT_NONE);
    NUM(6, CONFIG_FAULT_HEADER);
    NUM(6, CONFIG_FAULT_ACTION_TYPE);
    NUM(6, CONFIG_FAULT_ACTION_ARG);
    NUM(6, CONFIG_FAULT_MACRO_OP);
    NUM(6, CONFIG_FAULT_MACRO_ARG);
    NUM(6, CONFIG_FAULT_SETTING);
    NUM(6, CONFIG_FAULT_RESERVED);
    group_close(4);

    group_close(2);

    printf("\n}\n");
    return 0;
}
