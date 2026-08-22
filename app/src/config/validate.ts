/**
 * A mirror of the firmware's `config_validate()`, for instant feedback.
 *
 * The device stays the authority. This exists so the editor can refuse a bad
 * value while it is being typed instead of after a round trip, and so a "write
 * to device" button can be disabled rather than failing. Every rejection the
 * firmware can produce, an `ERR_INVALID` response still names authoritatively
 * with a `config_fault_t`, and `cells.locate()` turns that back into a cell.
 *
 * It mirrors `firmware/src/config.c` exactly, including the *order* checks run
 * in and the byte offset each one reports, because the contract test compares
 * this function's verdict against the mock's -- and the mock is what stands in
 * for the firmware when no board is attached. A divergence here would be an app
 * that thinks a config is fine and a board that refuses it.
 *
 * Note what is deliberately NOT checked, matching the firmware: an ACTION_NONE
 * cell's arguments are don't-care, and any 16-bit consumer usage is legal.
 */

import {
  ACTION,
  CONFIG_KEYS,
  CONFIG_MAGIC,
  CONFIG_SIZE,
  CONFIG_VERSION,
  ENC_COUNT,
  FAULT,
  MACRO_DELAY_MAX_MS,
  MACRO_OP,
  MACRO_SLOTS,
  MACRO_STEPS,
  MODE_COUNT,
  MODE_CYCLE,
  OFF,
  RESERVED_LEN,
  SLOT_NEXT,
  SLOT_PREV,
  STORAGE_SLOTS,
} from "../proto/constants";
import {
  cellOffset,
  getHeader,
  macroOffset,
  readCellAt,
  readStepAt,
  type Cell,
  type Step,
  type Table,
} from "./cells";

export interface Fault {
  code: number;
  offset: number;
}

/** `null` means valid, matching `config_validate()` returning true. */
export type Verdict = Fault | null;

/** One binding cell, at the offset it sits at. Mirrors `validate_action()`. */
export function validateAction(cell: Cell, offset: number): Verdict {
  const bad = (code: number): Fault => ({ code, offset });

  switch (cell.type) {
    case ACTION.NONE:
      // arg8 and arg16 are don't-care: a cleared cell is inert whatever else
      // is in it.
      return null;
    case ACTION.KEY:
      // The one check that prevents *wrong* behaviour rather than dead
      // behaviour: the firmware casts arg16 to uint8_t, so keycode 0x11E would
      // silently become 0x1E and type a different character. arg8 needs no
      // check -- all eight bits are valid HID modifiers.
      return cell.arg16 <= 0xff ? null : bad(FAULT.ACTION_ARG);
    case ACTION.CONSUMER:
      return null; // any 16-bit usage is legal
    case ACTION.MACRO:
      return cell.arg8 < MACRO_SLOTS ? null : bad(FAULT.ACTION_ARG);
    case ACTION.MIDI_NOTE:
      return cell.arg16 <= 127 && cell.arg8 <= 127 ? null : bad(FAULT.ACTION_ARG);
    case ACTION.MIDI_CC:
      // arg16 is a value when the cell is held and a step size when it is on a
      // detent; 0..127 is the honest bound for both.
      return cell.arg8 <= 127 && cell.arg16 <= 127 ? null : bad(FAULT.ACTION_ARG);
    case ACTION.MODE:
      return cell.arg8 < MODE_COUNT || cell.arg8 === MODE_CYCLE ? null : bad(FAULT.ACTION_ARG);
    case ACTION.SLOT:
      // Bounded on STORAGE_SLOTS because that is the bound `config_validate()`
      // spells; arg16 goes unchecked there too.
      return cell.arg8 < STORAGE_SLOTS || cell.arg8 === SLOT_NEXT || cell.arg8 === SLOT_PREV
        ? null
        : bad(FAULT.ACTION_ARG);
    default:
      return bad(FAULT.ACTION_TYPE);
  }
}

/** One macro step. Mirrors `validate_step()`. */
export function validateStep(cell: Step, offset: number): Verdict {
  const bad = (code: number): Fault => ({ code, offset });
  // Only DELAY reads it; every other op has to leave it zero. Checked per arm
  // rather than up front so an op we do not know is still an op problem.
  const arg16b = cell.arg16b ?? 0;

  switch (cell.type) {
    case MACRO_OP.END:
    case MACRO_OP.CONSUMER:
      return arg16b === 0 ? null : bad(FAULT.MACRO_ARG);
    case MACRO_OP.PRESS:
    case MACRO_OP.RELEASE:
    case MACRO_OP.TAP:
      return cell.arg16 <= 0xff && arg16b === 0 ? null : bad(FAULT.MACRO_ARG); // truncation, as above
    case MACRO_OP.DELAY:
      // arg16b === 0 is an exact wait; anything else is the top of a random
      // range and must be strictly above the bottom, so that a fixed wait has
      // exactly one encoding.
      return cell.arg16 <= MACRO_DELAY_MAX_MS &&
        (arg16b === 0 || (arg16b > cell.arg16 && arg16b <= MACRO_DELAY_MAX_MS))
        ? null
        : bad(FAULT.MACRO_ARG);
    default:
      return bad(FAULT.MACRO_OP);
  }
}

const ENCODER_TABLES: readonly Table[] = ["cw", "ccw", "sw"];

/**
 * The whole config. Returns the *first* problem, in the same order the firmware
 * finds it, so the offset this reports and the offset an `ERR_INVALID` reports
 * for the same config are the same byte.
 */
export function validateConfig(config: Uint8Array): Verdict {
  if (config.length !== CONFIG_SIZE) {
    return { code: FAULT.HEADER, offset: OFF.OFF_SIZE };
  }

  const header = getHeader(config);
  if (header.magic !== CONFIG_MAGIC) return { code: FAULT.HEADER, offset: OFF.OFF_MAGIC };
  if (header.version !== CONFIG_VERSION) return { code: FAULT.HEADER, offset: OFF.OFF_VERSION };
  if (header.size !== CONFIG_SIZE) return { code: FAULT.HEADER, offset: OFF.OFF_SIZE };

  // Bindings, mode-major then key table then the three encoder tables per
  // encoder -- the firmware's loop order, which decides which fault a config
  // with two problems reports.
  for (let mode = 0; mode < MODE_COUNT; mode++) {
    for (let i = 0; i < CONFIG_KEYS; i++) {
      const offset = cellOffset("key", mode, i);
      const verdict = validateAction(readCellAt(config, offset), offset);
      if (verdict) return verdict;
    }
    for (let i = 0; i < ENC_COUNT; i++) {
      for (const table of ENCODER_TABLES) {
        const offset = cellOffset(table, mode, i);
        const verdict = validateAction(readCellAt(config, offset), offset);
        if (verdict) return verdict;
      }
    }
  }

  const settings = {
    defaultMode: config[OFF.OFF_DEFAULT_MODE]!,
    midiChannel: config[OFF.OFF_MIDI_CHANNEL]!,
    midiVelocity: config[OFF.OFF_MIDI_VELOCITY]!,
    midiCcRelative: config[OFF.OFF_MIDI_CC_RELATIVE]!,
  };
  if (settings.defaultMode >= MODE_COUNT) {
    return { code: FAULT.SETTING, offset: OFF.OFF_DEFAULT_MODE };
  }
  if (settings.midiChannel > 15) return { code: FAULT.SETTING, offset: OFF.OFF_MIDI_CHANNEL };
  if (settings.midiVelocity > 127) return { code: FAULT.SETTING, offset: OFF.OFF_MIDI_VELOCITY };
  if (settings.midiCcRelative > 1) {
    return { code: FAULT.SETTING, offset: OFF.OFF_MIDI_CC_RELATIVE };
  }

  // The growth plan is "append into reserved, which is zeroed, so an old image
  // reads a new field as off". That only holds if nothing ever writes garbage
  // there, so a non-zero reserved byte is a rejection, not a warning.
  for (let i = 0; i < RESERVED_LEN; i++) {
    if (config[OFF.OFF_RESERVED + i] !== 0) {
      return { code: FAULT.RESERVED, offset: OFF.OFF_RESERVED + i };
    }
  }

  // Every step, including the tail past MACRO_END that the player never
  // reaches. Validating it makes an accepted config canonical: an editor that
  // shortens a macro cannot leave junk in the dead space.
  for (let slot = 0; slot < MACRO_SLOTS; slot++) {
    for (let step = 0; step < MACRO_STEPS; step++) {
      const offset = macroOffset(slot, step);
      const verdict = validateStep(readStepAt(config, offset), offset);
      if (verdict) return verdict;
    }
  }

  return null;
}
