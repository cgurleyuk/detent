/**
 * Reading and writing `detent_config_t` in place, as bytes.
 *
 * The config is held as the 3288 bytes the device sent and patched where it
 * needs changing -- never parsed into an object and rebuilt. `detent_proto.py`
 * says why, and it applies exactly as much here: "a round trip has to be
 * byte-identical, and the surest way to keep it that way is to never rebuild
 * the struct." Rebuilding would mean this code owning every reserved byte and
 * every macro tail, and getting one wrong turns a read-modify-write into a
 * silent edit somewhere the user never touched.
 *
 * Every offset comes from the generated constants.
 */

import {
  CELL_SIZE,
  CONFIG_KEYS,
  CONFIG_MAGIC,
  CONFIG_SIZE,
  CONFIG_VERSION,
  ENC_COUNT,
  MACRO_SLOTS,
  MACRO_STEPS,
  MATRIX_COLS,
  MODE_COUNT,
  OFF,
  STEP_SIZE,
} from "../proto/constants";

/** The four per-input binding tables, by the names the console's `bind` uses. */
export type Table = "key" | "cw" | "ccw" | "sw";

/** One 4-byte tagged binding cell: `action_t`. */
export interface Cell {
  /** `enum action_type`, or `enum macro_op` for a macro step. */
  type: number;
  arg8: number;
  arg16: number;
}

/**
 * One 6-byte macro step: `macro_step_t`.
 *
 * A `Cell` with a second 16-bit argument. Only MACRO_DELAY reads it -- non-zero
 * makes the wait a random draw from [arg16, arg16b] -- and the firmware refuses
 * a config that leaves it non-zero on any other op.
 *
 * Optional, and absent means zero: that is what `MS_TAP` and friends do on the
 * firmware side, where a designated initialiser zero-fills the field nobody
 * named. Reading always yields it; only the wait editor ever sets it.
 */
export interface Step extends Cell {
  arg16b?: number;
}

const BASE: Readonly<Record<Table, number>> = {
  key: OFF.OFF_KEY,
  cw: OFF.OFF_ENC_CW,
  ccw: OFF.OFF_ENC_CCW,
  sw: OFF.OFF_ENC_SW,
};

/** How many inputs each table holds per mode. All four are `[mode][index]`. */
const SPAN: Readonly<Record<Table, number>> = {
  key: CONFIG_KEYS,
  cw: ENC_COUNT,
  ccw: ENC_COUNT,
  sw: ENC_COUNT,
};

export const TABLES: readonly Table[] = ["key", "cw", "ccw", "sw"];

export function tableSpan(table: Table): number {
  return SPAN[table];
}

export function cellOffset(table: Table, mode: number, index: number): number {
  const span = SPAN[table];
  if (mode < 0 || mode >= MODE_COUNT) throw new RangeError(`mode ${mode}`);
  if (index < 0 || index >= span) throw new RangeError(`${table} index ${index}`);
  return BASE[table] + (mode * span + index) * CELL_SIZE;
}

export function macroOffset(slot: number, step: number): number {
  if (slot < 0 || slot >= MACRO_SLOTS) throw new RangeError(`macro slot ${slot}`);
  if (step < 0 || step >= MACRO_STEPS) throw new RangeError(`macro step ${step}`);
  return OFF.OFF_MACRO + (slot * MACRO_STEPS + step) * STEP_SIZE;
}

function view(config: Uint8Array): DataView {
  return new DataView(config.buffer, config.byteOffset, config.byteLength);
}

export function readCellAt(config: Uint8Array, offset: number): Cell {
  const v = view(config);
  return {
    type: v.getUint8(offset),
    arg8: v.getUint8(offset + 1),
    arg16: v.getUint16(offset + 2, true),
  };
}

export function writeCellAt(config: Uint8Array, offset: number, cell: Cell): void {
  const v = view(config);
  v.setUint8(offset, cell.type);
  v.setUint8(offset + 1, cell.arg8);
  v.setUint16(offset + 2, cell.arg16, true);
}

export function readStepAt(config: Uint8Array, offset: number): Step {
  const v = view(config);
  return {
    type: v.getUint8(offset),
    arg8: v.getUint8(offset + 1),
    arg16: v.getUint16(offset + 2, true),
    arg16b: v.getUint16(offset + 4, true),
  };
}

export function writeStepAt(config: Uint8Array, offset: number, step: Step): void {
  const v = view(config);
  v.setUint8(offset, step.type);
  v.setUint8(offset + 1, step.arg8);
  v.setUint16(offset + 2, step.arg16, true);
  v.setUint16(offset + 4, step.arg16b ?? 0, true);
}

export function getCell(config: Uint8Array, table: Table, mode: number, index: number): Cell {
  return readCellAt(config, cellOffset(table, mode, index));
}

export function setCell(
  config: Uint8Array,
  table: Table,
  mode: number,
  index: number,
  cell: Cell,
): void {
  writeCellAt(config, cellOffset(table, mode, index), cell);
}

export function getStep(config: Uint8Array, slot: number, step: number): Step {
  return readStepAt(config, macroOffset(slot, step));
}

export function setStep(config: Uint8Array, slot: number, step: number, cell: Step): void {
  writeStepAt(config, macroOffset(slot, step), cell);
}

/** How many steps a macro slot uses, i.e. the index of its first MACRO_END.
 *  MACRO_END is 0 so a zeroed slot is a valid empty macro, which is what
 *  erased flash reads as. */
export function macroLength(config: Uint8Array, slot: number): number {
  for (let step = 0; step < MACRO_STEPS; step++) {
    if (config[macroOffset(slot, step)] === 0) return step;
  }
  return MACRO_STEPS;
}

/** A macro slot's steps, up to but not including its terminating MACRO_END. */
export function readMacro(config: Uint8Array, slot: number): Step[] {
  const steps: Step[] = [];
  for (let step = 0; step < macroLength(config, slot); step++) {
    steps.push(getStep(config, slot, step));
  }
  return steps;
}

/**
 * Replace a macro slot wholesale, zeroing everything past the last step.
 *
 * The zero-fill is not tidiness. The firmware validates every step in the slot,
 * including the dead space past MACRO_END that the player never reaches --
 * deliberately, so that an accepted config is canonical and an editor that
 * shortens a macro cannot leave junk behind. Writing back a slot without
 * clearing the tail would leave the old steps sitting there, and the next
 * person to read the config would see a macro that is longer than the one that
 * was saved.
 *
 * @throws RangeError if there are more steps than the slot can hold.
 */
export function writeMacro(config: Uint8Array, slot: number, steps: readonly Step[]): void {
  if (steps.length > MACRO_STEPS) {
    throw new RangeError(`${steps.length} steps, max ${MACRO_STEPS}`);
  }
  for (let step = 0; step < MACRO_STEPS; step++) {
    const value = steps[step];
    writeStepAt(
      config,
      macroOffset(slot, step),
      value ?? { type: 0, arg8: 0, arg16: 0 },
    );
  }
}

/* --- The settings block ---------------------------------------------------- */

export interface Settings {
  defaultMode: number;
  midiChannel: number;
  midiVelocity: number;
  /** 0 = absolute (the firmware keeps a 0..127 value per CC and a detent steps
   *  it); 1 = relative binary offset, what an endless knob wants. */
  midiCcRelative: number;
}

export function getSettings(config: Uint8Array): Settings {
  const v = view(config);
  return {
    defaultMode: v.getUint8(OFF.OFF_DEFAULT_MODE),
    midiChannel: v.getUint8(OFF.OFF_MIDI_CHANNEL),
    midiVelocity: v.getUint8(OFF.OFF_MIDI_VELOCITY),
    midiCcRelative: v.getUint8(OFF.OFF_MIDI_CC_RELATIVE),
  };
}

export function setSettings(config: Uint8Array, settings: Settings): void {
  const v = view(config);
  v.setUint8(OFF.OFF_DEFAULT_MODE, settings.defaultMode);
  v.setUint8(OFF.OFF_MIDI_CHANNEL, settings.midiChannel);
  v.setUint8(OFF.OFF_MIDI_VELOCITY, settings.midiVelocity);
  v.setUint8(OFF.OFF_MIDI_CC_RELATIVE, settings.midiCcRelative);
}

/* --- Header ---------------------------------------------------------------- */

export interface Header {
  magic: number;
  version: number;
  size: number;
}

export function getHeader(config: Uint8Array): Header {
  const v = view(config);
  return {
    magic: v.getUint32(OFF.OFF_MAGIC, true),
    version: v.getUint16(OFF.OFF_VERSION, true),
    size: v.getUint16(OFF.OFF_SIZE, true),
  };
}

/** True if these bytes even claim to be a config this app understands. Used on
 *  a restored backup file before anything else looks at it. */
export function looksLikeConfig(bytes: Uint8Array): boolean {
  if (bytes.length !== CONFIG_SIZE) return false;
  const h = getHeader(bytes);
  return h.magic === CONFIG_MAGIC && h.version === CONFIG_VERSION && h.size === CONFIG_SIZE;
}

/* --- Naming inputs --------------------------------------------------------- */

/** The console's names for the inputs: `r0c0`, `e1cw`, `e0sw`. Kept identical
 *  so a spec pasted between the app, the console and `detent_proto.py` works
 *  everywhere. */
export function inputName(table: Table, index: number): string {
  if (table === "key") {
    return `r${Math.floor(index / MATRIX_COLS)}c${index % MATRIX_COLS}`;
  }
  return `e${index}${table}`;
}

/* --- Pointing at a rejected byte ------------------------------------------- */

export interface Location {
  kind: "header" | "binding" | "settings" | "reserved" | "macro" | "unknown";
  table?: Table;
  mode?: number;
  index?: number;
  slot?: number;
  step?: number;
  /** Something short enough to put in a message. */
  label: string;
}

/**
 * Turn a `config_fault_t.offset` back into the thing the user was editing.
 *
 * This is the whole reason the firmware reports an offset rather than just
 * "invalid": a rejection can land on the exact cell in the UI. The inverse of
 * `cellOffset` and `macroOffset`, and it must stay that way -- there is a test
 * that walks every cell through both directions.
 */
export function locate(offset: number): Location {
  if (offset < OFF.OFF_KEY) {
    return { kind: "header", label: "the config header" };
  }

  for (const table of TABLES) {
    const base = BASE[table];
    const span = SPAN[table];
    const bytes = MODE_COUNT * span * CELL_SIZE;
    if (offset >= base && offset < base + bytes) {
      const cell = Math.floor((offset - base) / CELL_SIZE);
      const mode = Math.floor(cell / span);
      const index = cell % span;
      return {
        kind: "binding",
        table,
        mode,
        index,
        label: `mode ${mode}, ${inputName(table, index)}`,
      };
    }
  }

  if (offset >= OFF.OFF_DEFAULT_MODE && offset < OFF.OFF_RESERVED) {
    const names = ["default mode", "MIDI channel", "MIDI velocity", "MIDI CC mode"];
    return { kind: "settings", label: names[offset - OFF.OFF_DEFAULT_MODE] ?? "a setting" };
  }

  if (offset >= OFF.OFF_RESERVED && offset < OFF.OFF_MACRO) {
    return { kind: "reserved", label: `reserved byte ${offset - OFF.OFF_RESERVED}` };
  }

  if (offset >= OFF.OFF_MACRO && offset < CONFIG_SIZE) {
    const cell = Math.floor((offset - OFF.OFF_MACRO) / STEP_SIZE);
    const slot = Math.floor(cell / MACRO_STEPS);
    const step = cell % MACRO_STEPS;
    return { kind: "macro", slot, step, label: `macro ${slot}, step ${step + 1}` };
  }

  return { kind: "unknown", label: `byte ${offset}` };
}
