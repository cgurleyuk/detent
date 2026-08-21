import { describe, expect, it } from "vitest";
import {
  CELL_SIZE,
  CONFIG_KEYS,
  CONFIG_SIZE,
  ENC_COUNT,
  MACRO_SLOTS,
  MACRO_STEPS,
  MODE_COUNT,
  OFF,
  STEP_SIZE,
} from "../proto/constants";
import {
  TABLES,
  cellOffset,
  getCell,
  inputName,
  locate,
  macroLength,
  macroOffset,
  readMacro,
  setCell,
  setStep,
  tableSpan,
  writeMacro,
} from "./cells";

const empty = () => new Uint8Array(CONFIG_SIZE);

describe("cellOffset", () => {
  it("agrees with the generated offsets at the start of each table", () => {
    expect(cellOffset("key", 0, 0)).toBe(OFF.OFF_KEY);
    expect(cellOffset("cw", 0, 0)).toBe(OFF.OFF_ENC_CW);
    expect(cellOffset("ccw", 0, 0)).toBe(OFF.OFF_ENC_CCW);
    expect(cellOffset("sw", 0, 0)).toBe(OFF.OFF_ENC_SW);
  });

  it("indexes [mode][input], so mode 1 follows all of mode 0", () => {
    expect(cellOffset("key", 1, 0)).toBe(OFF.OFF_KEY + CONFIG_KEYS * CELL_SIZE);
    expect(cellOffset("cw", 1, 0)).toBe(OFF.OFF_ENC_CW + ENC_COUNT * CELL_SIZE);
  });

  it("packs each table into exactly the space before the next", () => {
    // If a table overran, one binding would silently alias another's cell.
    const lastKey = cellOffset("key", MODE_COUNT - 1, CONFIG_KEYS - 1);
    expect(lastKey + CELL_SIZE).toBe(OFF.OFF_ENC_CW);
    const lastSw = cellOffset("sw", MODE_COUNT - 1, ENC_COUNT - 1);
    expect(lastSw + CELL_SIZE).toBe(OFF.OFF_DEFAULT_MODE);
  });

  it("refuses an out-of-range mode or index", () => {
    expect(() => cellOffset("key", MODE_COUNT, 0)).toThrow(RangeError);
    expect(() => cellOffset("key", 0, CONFIG_KEYS)).toThrow(RangeError);
    expect(() => cellOffset("cw", 0, ENC_COUNT)).toThrow(RangeError);
  });

  it("never lands two different inputs on the same byte", () => {
    const seen = new Set<number>();
    for (const table of TABLES) {
      for (let mode = 0; mode < MODE_COUNT; mode++) {
        for (let i = 0; i < tableSpan(table); i++) {
          const offset = cellOffset(table, mode, i);
          expect(seen.has(offset)).toBe(false);
          seen.add(offset);
        }
      }
    }
  });
});

describe("macroOffset", () => {
  it("starts where the generated constant says and fills to the end", () => {
    expect(macroOffset(0, 0)).toBe(OFF.OFF_MACRO);
    expect(macroOffset(MACRO_SLOTS - 1, MACRO_STEPS - 1) + STEP_SIZE).toBe(CONFIG_SIZE);
  });

  it("refuses an out-of-range slot or step", () => {
    expect(() => macroOffset(MACRO_SLOTS, 0)).toThrow(RangeError);
    expect(() => macroOffset(0, MACRO_STEPS)).toThrow(RangeError);
  });
});

describe("get/setCell", () => {
  it("round-trips a cell", () => {
    const config = empty();
    setCell(config, "key", 1, 5, { type: 4, arg8: 100, arg16: 0x1234 });
    expect(getCell(config, "key", 1, 5)).toEqual({ type: 4, arg8: 100, arg16: 0x1234 });
  });

  it("writes only its own four bytes", () => {
    const config = empty();
    config.fill(0xaa);
    setCell(config, "cw", 0, 1, { type: 1, arg8: 2, arg16: 3 });
    const offset = cellOffset("cw", 0, 1);
    expect(config[offset - 1]).toBe(0xaa);
    expect(config[offset + CELL_SIZE]).toBe(0xaa);
  });

  it("stores arg16 little-endian", () => {
    const config = empty();
    setCell(config, "key", 0, 0, { type: 0, arg8: 0, arg16: 0x0102 });
    const offset = cellOffset("key", 0, 0);
    expect([config[offset + 2], config[offset + 3]]).toEqual([0x02, 0x01]);
  });
});

describe("macroLength", () => {
  it("is zero for an erased slot, which reads as a valid empty macro", () => {
    expect(macroLength(empty(), 0)).toBe(0);
  });

  it("counts up to the first MACRO_END", () => {
    const config = empty();
    for (let i = 0; i < 3; i++) setStep(config, 2, i, { type: 3, arg8: 0, arg16: 0x04 });
    expect(macroLength(config, 2)).toBe(3);
  });

  it("saturates at MACRO_STEPS when the slot is full", () => {
    const config = empty();
    for (let i = 0; i < MACRO_STEPS; i++) setStep(config, 0, i, { type: 3, arg8: 0, arg16: 4 });
    expect(macroLength(config, 0)).toBe(MACRO_STEPS);
  });
});

describe("inputName", () => {
  it("uses the console's vocabulary", () => {
    expect(inputName("key", 0)).toBe("r0c0");
    expect(inputName("key", 5)).toBe("r1c1");
    expect(inputName("key", 15)).toBe("r3c3");
    expect(inputName("cw", 0)).toBe("e0cw");
    expect(inputName("sw", 1)).toBe("e1sw");
  });
});

describe("locate", () => {
  /*
   * This is the inverse of cellOffset and macroOffset, and it is what turns an
   * ERR_INVALID fault offset back into the cell the user was editing. If the
   * two ever disagree the app points at the wrong key, which is worse than not
   * pointing at all -- so walk every cell through both directions.
   */
  it("inverts cellOffset for every binding", () => {
    for (const table of TABLES) {
      for (let mode = 0; mode < MODE_COUNT; mode++) {
        for (let index = 0; index < tableSpan(table); index++) {
          expect(locate(cellOffset(table, mode, index))).toMatchObject({
            kind: "binding",
            table,
            mode,
            index,
          });
        }
      }
    }
  });

  it("inverts macroOffset for every step", () => {
    for (let slot = 0; slot < MACRO_SLOTS; slot++) {
      for (let step = 0; step < MACRO_STEPS; step++) {
        expect(locate(macroOffset(slot, step))).toMatchObject({ kind: "macro", slot, step });
      }
    }
  });

  it("resolves an offset in the middle of a macro step to that step", () => {
    // A step is six bytes and a binding cell four, so locate() has to use the
    // right stride for the region -- one shared CELL_SIZE would drift a step
    // further out with every slot.
    const base = macroOffset(9, 4);
    for (let byte = 0; byte < STEP_SIZE; byte++) {
      expect(locate(base + byte)).toMatchObject({ kind: "macro", slot: 9, step: 4 });
    }
  });

  it("resolves an offset in the middle of a cell to that cell", () => {
    // The firmware reports the offset of the field, but a future fault could
    // name a byte inside one; landing on the containing cell is right either way.
    const base = cellOffset("key", 1, 3);
    for (let byte = 0; byte < CELL_SIZE; byte++) {
      expect(locate(base + byte)).toMatchObject({ kind: "binding", mode: 1, index: 3 });
    }
  });

  it("names the header, the settings and the reserved block", () => {
    expect(locate(OFF.OFF_MAGIC).kind).toBe("header");
    expect(locate(OFF.OFF_VERSION).kind).toBe("header");
    expect(locate(OFF.OFF_DEFAULT_MODE)).toMatchObject({ kind: "settings" });
    expect(locate(OFF.OFF_MIDI_CHANNEL).label).toBe("MIDI channel");
    expect(locate(OFF.OFF_RESERVED)).toMatchObject({ kind: "reserved" });
  });

  it("classifies every byte of the config as something", () => {
    for (let offset = 0; offset < CONFIG_SIZE; offset++) {
      expect(locate(offset).kind).not.toBe("unknown");
    }
  });
});

describe("readMacro / writeMacro", () => {
  it("round-trips a macro", () => {
    const config = empty();
    const steps = [
      { type: 3, arg8: 0, arg16: 0x07, arg16b: 0 },
      { type: 4, arg8: 0, arg16: 250, arg16b: 1000 }, // a random wait
      { type: 3, arg8: 2, arg16: 0x08, arg16b: 0 },
    ];
    writeMacro(config, 5, steps);
    expect(readMacro(config, 5)).toEqual(steps);
    expect(macroLength(config, 5)).toBe(3);
  });

  it("zeroes the tail, so a shortened macro leaves nothing behind", () => {
    // The firmware validates the dead space past MACRO_END on purpose, so that
    // an accepted config is canonical. Writing a shorter macro over a longer
    // one must not leave the old steps sitting there.
    const config = empty();
    writeMacro(config, 0, Array.from({ length: 6 }, () => ({ type: 3, arg8: 0, arg16: 4 })));
    writeMacro(config, 0, [{ type: 3, arg8: 0, arg16: 4 }]);

    expect(macroLength(config, 0)).toBe(1);
    const tail = config.subarray(macroOffset(0, 1), macroOffset(0, MACRO_STEPS - 1) + STEP_SIZE);
    expect(tail.every((b) => b === 0)).toBe(true);
  });

  it("writes an empty macro as an entirely zeroed slot", () => {
    const config = empty();
    writeMacro(config, 2, [{ type: 3, arg8: 0, arg16: 4 }]);
    writeMacro(config, 2, []);
    expect(readMacro(config, 2)).toEqual([]);
    expect(macroLength(config, 2)).toBe(0);
  });

  it("does not touch a neighbouring slot", () => {
    const config = empty();
    writeMacro(config, 3, [{ type: 3, arg8: 0, arg16: 9 }]);
    writeMacro(config, 2, Array.from({ length: MACRO_STEPS }, () => ({ type: 3, arg8: 0, arg16: 1 })));
    expect(readMacro(config, 3)).toEqual([{ type: 3, arg8: 0, arg16: 9, arg16b: 0 }]);
  });

  it("fills the slot exactly, with no terminator to spare", () => {
    const config = empty();
    const full = Array.from({ length: MACRO_STEPS }, (_, i) => ({
      type: 3,
      arg8: 0,
      arg16: i + 1,
      arg16b: 0,
    }));
    writeMacro(config, 0, full);
    expect(macroLength(config, 0)).toBe(MACRO_STEPS);
    expect(readMacro(config, 0)).toEqual(full);
  });

  it("refuses more steps than the slot holds", () => {
    const config = empty();
    const tooMany = Array.from({ length: MACRO_STEPS + 1 }, () => ({ type: 3, arg8: 0, arg16: 4 }));
    expect(() => writeMacro(config, 0, tooMany)).toThrow(RangeError);
  });
});
