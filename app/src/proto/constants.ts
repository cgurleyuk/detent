/**
 * The firmware's wire constants, as named TypeScript values.
 *
 * The numbers themselves come from `protocol/constants.json`, which
 * `protocol/gen_constants.c` prints from the real firmware headers via `sizeof`
 * and `offsetof`. That file is imported directly rather than copied or
 * regenerated into TypeScript: a second artifact could go stale, and not having
 * anything that can go stale is the entire reason `protocol/` exists.
 *
 * `scripts/check.sh` fails if `constants.json` has drifted from the headers, so
 * everything below is as true as the firmware it was generated from.
 *
 * This file only names things. It re-exports with the same identifiers
 * `scripts/detent_proto.py` uses, so the two clients can be read side by side.
 */

import C from "../../../protocol/constants.json";

/* --- USB identity ---------------------------------------------------------- */

/**
 * These are the stock Raspberry Pi Pico IDs, kept deliberately (see
 * `firmware/src/usb_ids.h`). So they identify every other Pico too, and a host
 * must NOT conclude from them alone that it has found a detent -- a HELLO round
 * trip is the arbiter. WebHID's device filter uses them only to narrow the
 * chooser.
 */
export const VID = C.usb.USBD_VID;
export const PID = C.usb.USBD_PID;

/**
 * The config interface's vendor-defined usage page. This is what actually picks
 * the right collection out of the several this composite device exposes, and
 * it is why the protocol got its own interface: no OS claims a vendor page, and
 * both Windows and macOS refuse user-mode access to keyboard collections.
 */
export const USAGE_PAGE = C.usb.USBD_RAWHID_USAGE_PAGE;
export const USAGE = C.usb.USBD_RAWHID_USAGE;
export const RAWHID_INTERFACE = C.usb.USBD_ITF_RAWHID;

/* --- The board ------------------------------------------------------------- */

/**
 * What board this bundle was generated against, and what is populated on it.
 *
 * Read these to know what the app was *built* for. To know what is on the end
 * of the cable, read `DeviceInfo.boardModel` / `.boardCaps` from the HELLO
 * handshake -- a bundle and a board can disagree, and the board wins.
 *
 * Unlike everything else in this file, the geometry these describe is not
 * universal: `CONFIG_KEYS` and `ENC_COUNT` size the binding tables, so a board
 * with different geometry produces a different config layout and would need its
 * own generated constants. See `protocol/README.md`.
 */
export const BOARD_MODEL = C.board.BOARD_MODEL;
export const BOARD_NAME = C.board.BOARD_NAME;
export const BOARD_HAS_ENC_SW = C.board.BOARD_HAS_ENC_SW;

/** The known board models. Wire values: never renumber, only append. */
export const BOARD = {
  DETENT_REV_A: C.board.BOARD_MODEL_DETENT_REV_A,
} as const;

/**
 * `proto_info_t.board_caps` bits: which optional inputs a board actually has.
 *
 * An unset bit means "not present", so a client that does not know a bit simply
 * does not offer the feature. `ENC_SW` is the one that exists today: rev A is
 * populated with switchless encoders and does not route the shaft switch pads,
 * so its `enc_sw` binding table is real config bytes with no hardware behind
 * them. The bytes stay on every board -- removing them would move every offset
 * after them -- and this bit is what says whether to draw the control.
 */
export const CAP = {
  ENC_SW: C.proto.PROTO_CAP_ENC_SW,
} as const;

/* --- Frames ---------------------------------------------------------------- */

export const PROTO_VERSION = C.proto.PROTO_VERSION;
export const FRAME_SIZE = C.proto.PROTO_FRAME_SIZE;
export const HEADER_SIZE = C.proto.PROTO_HEADER_SIZE;
export const DATA_SIZE = C.proto.PROTO_DATA_SIZE;
export const CHUNKS = C.proto.PROTO_CHUNKS;

export const FRAME_OFF = C.proto.frame;
export const INFO_OFF = C.proto.info;
export const SLOT_OFF = C.proto.slot;
export const INFO_SIZE = C.proto.SIZEOF_INFO;
export const SLOT_SIZE = C.proto.SIZEOF_SLOT;

/* --- The config payload ---------------------------------------------------- */

export const CONFIG_MAGIC = C.config.CONFIG_MAGIC;
export const CONFIG_VERSION = C.config.CONFIG_VERSION;
export const CONFIG_SIZE = C.config.CONFIG_SIZE;

export const CONFIG_KEYS = C.config.CONFIG_KEYS;
export const MATRIX_ROWS = C.config.MATRIX_ROWS;
export const MATRIX_COLS = C.config.MATRIX_COLS;
export const ENC_COUNT = C.config.ENC_COUNT;
export const MODE_COUNT = C.config.MODE_COUNT;
export const MACRO_SLOTS = C.config.MACRO_SLOTS;
export const MACRO_STEPS = C.config.MACRO_STEPS;

/** A binding cell: `sizeof(action_t)`. */
export const CELL_SIZE = C.config.SIZEOF_ACTION;

/** A macro step: `sizeof(macro_step_t)`. Two bytes wider than a binding cell
 *  since config v3, because only a step carries two 16-bit numbers at once --
 *  the ends of a MACRO_DELAY's random range. Kept as its own constant rather
 *  than assumed equal to CELL_SIZE, which is what they were through v2. */
export const STEP_SIZE = C.config.SIZEOF_MACRO_STEP;

export const MODE_CYCLE = C.config.MODE_CYCLE;
export const SLOT_NONE = C.config.CONFIG_SLOT_NONE;

/* ACTION_SLOT's two sentinels: step to the adjacent profile rather than naming
 * one. SLOT_NEXT is 255, the same number as SLOT_NONE above -- unrelated
 * namespaces (an action's arg8 against a DeviceInfo.activeSlot), and the
 * firmware spells them as two constants for the same reason. */
export const SLOT_NEXT = C.config.SLOT_NEXT;
export const SLOT_PREV = C.config.SLOT_PREV;
export const MACRO_DELAY_MAX_MS = C.config.CONFIG_MACRO_DELAY_MAX_MS;
export const RESERVED_LEN = C.config.RESERVED_LEN;

export const OFF = C.config.offsets;
export const FAULT_OFF = C.config.fault;

/* --- Flash slots ----------------------------------------------------------- */

export const STORAGE_SLOTS = C.storage.STORAGE_SLOTS;
export const STORAGE_NAME_LEN = C.storage.STORAGE_NAME_LEN;

/* --- Enumerations ---------------------------------------------------------- */

/*
 * Spelled out rather than derived by stripping prefixes off the JSON keys:
 * these are the values the whole client branches on, and a typo in a computed
 * key would be a runtime `undefined` where an explicit member is a compile
 * error. The JSON is still the only source of the numbers.
 */

export const CMD = {
  HELLO: C.enums.proto_cmd.PROTO_CMD_HELLO,
  STATUS: C.enums.proto_cmd.PROTO_CMD_STATUS,
  READ_BEGIN: C.enums.proto_cmd.PROTO_CMD_READ_BEGIN,
  READ_CHUNK: C.enums.proto_cmd.PROTO_CMD_READ_CHUNK,
  WRITE_BEGIN: C.enums.proto_cmd.PROTO_CMD_WRITE_BEGIN,
  WRITE_CHUNK: C.enums.proto_cmd.PROTO_CMD_WRITE_CHUNK,
  APPLY: C.enums.proto_cmd.PROTO_CMD_APPLY,
  ABORT: C.enums.proto_cmd.PROTO_CMD_ABORT,
  DEFAULTS: C.enums.proto_cmd.PROTO_CMD_DEFAULTS,
  SAVE: C.enums.proto_cmd.PROTO_CMD_SAVE,
  SLOT_INFO: C.enums.proto_cmd.PROTO_CMD_SLOT_INFO,
  LOAD: C.enums.proto_cmd.PROTO_CMD_LOAD,
  USE: C.enums.proto_cmd.PROTO_CMD_USE,
  ERASE: C.enums.proto_cmd.PROTO_CMD_ERASE,
  NAME: C.enums.proto_cmd.PROTO_CMD_NAME,
  SLOT_READ_BEGIN: C.enums.proto_cmd.PROTO_CMD_SLOT_READ_BEGIN,
  SLOT_WRITE: C.enums.proto_cmd.PROTO_CMD_SLOT_WRITE,
} as const;

export const STATUS = {
  OK: C.enums.proto_status.PROTO_OK,
  ERR_CMD: C.enums.proto_status.PROTO_ERR_CMD,
  ERR_SEQUENCE: C.enums.proto_status.PROTO_ERR_SEQUENCE,
  ERR_ARG: C.enums.proto_status.PROTO_ERR_ARG,
  ERR_SIZE: C.enums.proto_status.PROTO_ERR_SIZE,
  ERR_CRC: C.enums.proto_status.PROTO_ERR_CRC,
  ERR_INVALID: C.enums.proto_status.PROTO_ERR_INVALID,
  ERR_BUSY: C.enums.proto_status.PROTO_ERR_BUSY,
  ERR_STORAGE: C.enums.proto_status.PROTO_ERR_STORAGE,
  ERR_SLOT_EMPTY: C.enums.proto_status.PROTO_ERR_SLOT_EMPTY,
  ERR_FLAGS: C.enums.proto_status.PROTO_ERR_FLAGS,
} as const;

export const STATE = {
  IDLE: C.enums.proto_state.PROTO_STATE_IDLE,
  READING: C.enums.proto_state.PROTO_STATE_READING,
  WRITING: C.enums.proto_state.PROTO_STATE_WRITING,
  STAGED: C.enums.proto_state.PROTO_STATE_STAGED,
} as const;

export const ACTION = {
  NONE: C.enums.action_type.ACTION_NONE,
  KEY: C.enums.action_type.ACTION_KEY,
  CONSUMER: C.enums.action_type.ACTION_CONSUMER,
  MACRO: C.enums.action_type.ACTION_MACRO,
  MIDI_NOTE: C.enums.action_type.ACTION_MIDI_NOTE,
  MIDI_CC: C.enums.action_type.ACTION_MIDI_CC,
  MODE: C.enums.action_type.ACTION_MODE,
  SLOT: C.enums.action_type.ACTION_SLOT,
} as const;

export const MACRO_OP = {
  END: C.enums.macro_op.MACRO_END,
  PRESS: C.enums.macro_op.MACRO_PRESS,
  RELEASE: C.enums.macro_op.MACRO_RELEASE,
  TAP: C.enums.macro_op.MACRO_TAP,
  DELAY: C.enums.macro_op.MACRO_DELAY,
  CONSUMER: C.enums.macro_op.MACRO_CONSUMER,
} as const;

export const FAULT = {
  NONE: C.enums.config_fault_code.CONFIG_FAULT_NONE,
  HEADER: C.enums.config_fault_code.CONFIG_FAULT_HEADER,
  ACTION_TYPE: C.enums.config_fault_code.CONFIG_FAULT_ACTION_TYPE,
  ACTION_ARG: C.enums.config_fault_code.CONFIG_FAULT_ACTION_ARG,
  MACRO_OP: C.enums.config_fault_code.CONFIG_FAULT_MACRO_OP,
  MACRO_ARG: C.enums.config_fault_code.CONFIG_FAULT_MACRO_ARG,
  SETTING: C.enums.config_fault_code.CONFIG_FAULT_SETTING,
  RESERVED: C.enums.config_fault_code.CONFIG_FAULT_RESERVED,
} as const;

/** Wire value -> the name `proto.h` gives it, for error messages. */
export const STATUS_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(C.enums.proto_status).map(([name, value]) => [value, name.slice("PROTO_".length)]),
);

/** Wire value -> prose, for humans reading a rejection. The wording is local;
 *  only the numbers come from the firmware. */
export const FAULT_TEXT: Readonly<Record<number, string>> = {
  [FAULT.NONE]: "none",
  [FAULT.HEADER]: "header",
  [FAULT.ACTION_TYPE]: "action type",
  [FAULT.ACTION_ARG]: "action argument",
  [FAULT.MACRO_OP]: "macro op",
  [FAULT.MACRO_ARG]: "macro argument",
  [FAULT.SETTING]: "setting",
  [FAULT.RESERVED]: "reserved byte",
};
