import { describe, expect, it } from "vitest";
import {
  ACTION,
  MACRO_SLOTS,
  MODE_COUNT,
  MODE_CYCLE,
  SLOT_NEXT,
  SLOT_PREV,
  STORAGE_SLOTS,
} from "../proto/constants";
import type { Cell } from "./cells";
import { GrammarError, formatAction, parseActionText, parseNumber } from "./grammar";

/** Every cell that is valid, which is the domain the round trip has to hold on. */
function everyValidCell(): Cell[] {
  const cells: Cell[] = [{ type: ACTION.NONE, arg8: 0, arg16: 0 }];

  for (const mods of [0, 1, 0x22, 0xff]) {
    for (let keycode = 0; keycode <= 0xff; keycode++) {
      cells.push({ type: ACTION.KEY, arg8: mods, arg16: keycode });
    }
  }
  for (const usage of [0, 1, 0xe9, 0x1234, 0xffff]) {
    cells.push({ type: ACTION.CONSUMER, arg8: 0, arg16: usage });
  }
  for (let slot = 0; slot < MACRO_SLOTS; slot++) {
    cells.push({ type: ACTION.MACRO, arg8: slot, arg16: 0 });
  }
  for (const velocity of [0, 64, 127]) {
    for (let note = 0; note <= 127; note++) {
      cells.push({ type: ACTION.MIDI_NOTE, arg8: velocity, arg16: note });
    }
  }
  for (const cc of [0, 16, 127]) {
    for (const value of [0, 1, 64, 127]) {
      cells.push({ type: ACTION.MIDI_CC, arg8: cc, arg16: value });
    }
  }
  for (let mode = 0; mode < MODE_COUNT; mode++) {
    cells.push({ type: ACTION.MODE, arg8: mode, arg16: 0 });
  }
  cells.push({ type: ACTION.MODE, arg8: MODE_CYCLE, arg16: 0 });
  for (let slot = 0; slot < STORAGE_SLOTS; slot++) {
    cells.push({ type: ACTION.SLOT, arg8: slot, arg16: 0 });
  }
  cells.push({ type: ACTION.SLOT, arg8: SLOT_NEXT, arg16: 0 });
  cells.push({ type: ACTION.SLOT, arg8: SLOT_PREV, arg16: 0 });

  return cells;
}

describe("the bind grammar", () => {
  /*
   * The property the whole grammar rests on, and the reason it is allowed to
   * stay hand-written in three languages instead of being generated: a dump has
   * to be re-typable. If `formatAction` gained a label or dropped an `0x`, this
   * is what would catch it.
   */
  it("round-trips every valid cell", () => {
    const cells = everyValidCell();
    expect(cells.length).toBeGreaterThan(1000);
    for (const cell of cells) {
      expect(parseActionText(formatAction(cell)), formatAction(cell)).toEqual(cell);
    }
  });

  it("emits exactly what the console's `d` prints", () => {
    // These strings are the interop contract with console.c and
    // detent_proto.py. Changing one means changing all three.
    expect(formatAction({ type: ACTION.NONE, arg8: 0, arg16: 0 })).toBe("none");
    expect(formatAction({ type: ACTION.KEY, arg8: 0x02, arg16: 0x1e })).toBe("key   0x02 0x1e");
    expect(formatAction({ type: ACTION.CONSUMER, arg8: 0, arg16: 0xe9 })).toBe("cons  0x00e9");
    expect(formatAction({ type: ACTION.MACRO, arg8: 3, arg16: 0 })).toBe("macro 3");
    expect(formatAction({ type: ACTION.MIDI_NOTE, arg8: 100, arg16: 48 })).toBe("note  48 100");
    expect(formatAction({ type: ACTION.MIDI_CC, arg8: 16, arg16: 2 })).toBe("cc    16 2");
    expect(formatAction({ type: ACTION.MODE, arg8: MODE_CYCLE, arg16: 0 })).toBe("mode  cycle");
    expect(formatAction({ type: ACTION.MODE, arg8: 1, arg16: 0 })).toBe("mode  1");
    expect(formatAction({ type: ACTION.SLOT, arg8: SLOT_NEXT, arg16: 0 })).toBe("slot  next");
    expect(formatAction({ type: ACTION.SLOT, arg8: SLOT_PREV, arg16: 0 })).toBe("slot  prev");
    expect(formatAction({ type: ACTION.SLOT, arg8: 2, arg16: 0 })).toBe("slot  2");
  });

  it("parses the README's examples", () => {
    expect(parseActionText("key 0x1e")).toEqual({ type: ACTION.KEY, arg8: 0, arg16: 0x1e });
    expect(parseActionText("cc 16 2")).toEqual({ type: ACTION.MIDI_CC, arg8: 16, arg16: 2 });
  });

  it("reads `note <note> <velocity>` in that order", () => {
    // The spec order is the reverse of the struct order, and getting it
    // backwards would silently swap pitch and loudness.
    expect(parseActionText("note 60 90")).toEqual({
      type: ACTION.MIDI_NOTE,
      arg8: 90,
      arg16: 60,
    });
  });

  it("rejects an unknown verb and a wrong argument count", () => {
    expect(() => parseActionText("frobnicate 1")).toThrow(GrammarError);
    expect(() => parseActionText("cons")).toThrow(GrammarError);
    expect(() => parseActionText("cc 1")).toThrow(GrammarError);
    expect(() => parseActionText("key 1 2 3")).toThrow(GrammarError);
  });

  it("rejects arguments outside what the firmware would accept", () => {
    expect(() => parseActionText("key 0x100")).toThrow(GrammarError);
    expect(() => parseActionText("note 128")).toThrow(GrammarError);
    expect(() => parseActionText(`macro ${MACRO_SLOTS}`)).toThrow(GrammarError);
    expect(() => parseActionText(`mode ${MODE_COUNT}`)).toThrow(GrammarError);
    expect(() => parseActionText(`slot ${STORAGE_SLOTS}`)).toThrow(GrammarError);
  });
});

describe("parseNumber", () => {
  it("takes decimal and explicit hex", () => {
    expect(parseNumber("10", 0xff)).toBe(10);
    expect(parseNumber("0x10", 0xff)).toBe(16);
    expect(parseNumber("0X1E", 0xff)).toBe(30);
  });

  it("refuses bare hex rather than guessing", () => {
    // `10` cannot be allowed to mean both ten and sixteen, so `1e` is an error
    // and not an invitation.
    expect(() => parseNumber("1e", 0xff)).toThrow(GrammarError);
    expect(() => parseNumber("ff", 0xff)).toThrow(GrammarError);
  });

  it("does not treat a leading zero as octal", () => {
    expect(parseNumber("010", 0xff)).toBe(10);
  });

  it("enforces the limit", () => {
    expect(() => parseNumber("256", 0xff)).toThrow(GrammarError);
    expect(parseNumber("255", 0xff)).toBe(255);
  });

  it("rejects junk", () => {
    expect(() => parseNumber("", 0xff)).toThrow(GrammarError);
    expect(() => parseNumber("0x", 0xff)).toThrow(GrammarError);
    expect(() => parseNumber("-1", 0xff)).toThrow(GrammarError);
    expect(() => parseNumber("1.5", 0xff)).toThrow(GrammarError);
  });
});
