import { describe, expect, it } from "vitest";
import {
  ACTION,
  CONFIG_MAGIC,
  CONFIG_VERSION,
  FAULT,
  MACRO_DELAY_MAX_MS,
  MACRO_OP,
  MACRO_SLOTS,
  MODE_COUNT,
  MODE_CYCLE,
  OFF,
  RESERVED_LEN,
  SLOT_NEXT,
  SLOT_PREV,
  STORAGE_SLOTS,
} from "../proto/constants";
import { mockDefaultConfig } from "../proto/mock";
import { cellOffset, macroOffset, setCell, setStep } from "./cells";
import { validateConfig } from "./validate";

const good = () => mockDefaultConfig();

describe("validateConfig", () => {
  it("accepts a well-formed config", () => {
    expect(validateConfig(good())).toBeNull();
  });

  it("rejects a wrong size before looking at anything else", () => {
    expect(validateConfig(new Uint8Array(10))).toEqual({
      code: FAULT.HEADER,
      offset: OFF.OFF_SIZE,
    });
  });

  it("names the header field it objected to", () => {
    const cases: [string, (c: Uint8Array) => void, number][] = [
      ["magic", (c) => new DataView(c.buffer).setUint32(OFF.OFF_MAGIC, 0, true), OFF.OFF_MAGIC],
      [
        "version",
        (c) => new DataView(c.buffer).setUint16(OFF.OFF_VERSION, CONFIG_VERSION + 1, true),
        OFF.OFF_VERSION,
      ],
      ["size", (c) => new DataView(c.buffer).setUint16(OFF.OFF_SIZE, 99, true), OFF.OFF_SIZE],
    ];
    for (const [what, mutate, offset] of cases) {
      const config = good();
      mutate(config);
      expect(validateConfig(config), what).toEqual({ code: FAULT.HEADER, offset });
    }
  });

  it("rejects an unknown action type at that cell's offset", () => {
    const config = good();
    setCell(config, "key", 0, 0, { type: 99, arg8: 0, arg16: 0 });
    expect(validateConfig(config)).toEqual({
      code: FAULT.ACTION_TYPE,
      offset: cellOffset("key", 0, 0),
    });
  });

  it("rejects a keycode above 0xFF", () => {
    // The firmware casts arg16 to uint8_t, so 0x11E would silently become 0x1E
    // and type a different character. This is the one action check that
    // prevents wrong behaviour rather than dead behaviour.
    const config = good();
    setCell(config, "key", 0, 0, { type: ACTION.KEY, arg8: 0, arg16: 0x11e });
    expect(validateConfig(config)).toEqual({
      code: FAULT.ACTION_ARG,
      offset: cellOffset("key", 0, 0),
    });
  });

  it("accepts a keycode of exactly 0xFF", () => {
    const config = good();
    setCell(config, "key", 0, 0, { type: ACTION.KEY, arg8: 0xff, arg16: 0xff });
    expect(validateConfig(config)).toBeNull();
  });

  it("ignores the arguments of a cleared cell", () => {
    // ACTION_NONE is inert whatever else is in it, and the firmware agrees.
    const config = good();
    setCell(config, "key", 0, 0, { type: ACTION.NONE, arg8: 0xff, arg16: 0xffff });
    expect(validateConfig(config)).toBeNull();
  });

  it("accepts any 16-bit consumer usage", () => {
    const config = good();
    setCell(config, "key", 0, 0, { type: ACTION.CONSUMER, arg8: 0, arg16: 0xffff });
    expect(validateConfig(config)).toBeNull();
  });

  it("bounds macro slots, notes, CCs, modes and profile slots", () => {
    const cases: [string, Parameters<typeof setCell>[4]][] = [
      ["macro slot past the end", { type: ACTION.MACRO, arg8: MACRO_SLOTS, arg16: 0 }],
      ["note above 127", { type: ACTION.MIDI_NOTE, arg8: 0, arg16: 128 }],
      ["velocity above 127", { type: ACTION.MIDI_NOTE, arg8: 128, arg16: 60 }],
      ["cc number above 127", { type: ACTION.MIDI_CC, arg8: 128, arg16: 0 }],
      ["cc value above 127", { type: ACTION.MIDI_CC, arg8: 16, arg16: 128 }],
      ["mode past the end", { type: ACTION.MODE, arg8: MODE_COUNT, arg16: 0 }],
      ["profile slot past the end", { type: ACTION.SLOT, arg8: STORAGE_SLOTS, arg16: 0 }],
    ];
    for (const [what, cell] of cases) {
      const config = good();
      setCell(config, "key", 0, 0, cell);
      expect(validateConfig(config), what).toEqual({
        code: FAULT.ACTION_ARG,
        offset: cellOffset("key", 0, 0),
      });
    }
  });

  it("accepts MODE_CYCLE, which is not a mode number", () => {
    const config = good();
    setCell(config, "key", 0, 0, { type: ACTION.MODE, arg8: MODE_CYCLE, arg16: 0 });
    expect(validateConfig(config)).toBeNull();
  });

  it("accepts SLOT_NEXT and SLOT_PREV, which are not slot numbers", () => {
    for (const sentinel of [SLOT_NEXT, SLOT_PREV]) {
      const config = good();
      setCell(config, "key", 0, 0, { type: ACTION.SLOT, arg8: sentinel, arg16: 0 });
      expect(validateConfig(config), String(sentinel)).toBeNull();
    }
  });

  it("checks the encoder tables too, not just the keys", () => {
    const config = good();
    setCell(config, "ccw", 1, 1, { type: 99, arg8: 0, arg16: 0 });
    expect(validateConfig(config)).toEqual({
      code: FAULT.ACTION_TYPE,
      offset: cellOffset("ccw", 1, 1),
    });
  });

  it("bounds the settings block", () => {
    const cases: [string, number, number][] = [
      ["default mode", OFF.OFF_DEFAULT_MODE, MODE_COUNT],
      ["midi channel", OFF.OFF_MIDI_CHANNEL, 16],
      ["midi velocity", OFF.OFF_MIDI_VELOCITY, 128],
      ["cc relative", OFF.OFF_MIDI_CC_RELATIVE, 2],
    ];
    for (const [what, offset, firstBad] of cases) {
      const config = good();
      config[offset] = firstBad;
      expect(validateConfig(config), what).toEqual({ code: FAULT.SETTING, offset });
    }
  });

  it("rejects any non-zero reserved byte, naming which one", () => {
    // The growth plan is "append into reserved, which is zeroed, so an old
    // image reads a new field as off". That only holds if nothing writes
    // garbage there.
    for (const i of [0, 1, RESERVED_LEN - 1]) {
      const config = good();
      config[OFF.OFF_RESERVED + i] = 1;
      expect(validateConfig(config)).toEqual({
        code: FAULT.RESERVED,
        offset: OFF.OFF_RESERVED + i,
      });
    }
  });

  it("rejects an unknown macro op", () => {
    const config = good();
    setStep(config, 0, 0, { type: 0x63, arg8: 0, arg16: 0 });
    expect(validateConfig(config)).toEqual({
      code: FAULT.MACRO_OP,
      offset: macroOffset(0, 0),
    });
  });

  it("bounds a macro delay", () => {
    const config = good();
    setStep(config, 1, 0, { type: MACRO_OP.DELAY, arg8: 0, arg16: MACRO_DELAY_MAX_MS + 1 });
    expect(validateConfig(config)).toEqual({
      code: FAULT.MACRO_ARG,
      offset: macroOffset(1, 0),
    });

    const ok = good();
    setStep(ok, 1, 0, { type: MACRO_OP.DELAY, arg8: 0, arg16: MACRO_DELAY_MAX_MS });
    expect(validateConfig(ok)).toBeNull();
  });

  it("accepts a random wait and bounds both of its ends", () => {
    const ok = good();
    setStep(ok, 1, 0, { type: MACRO_OP.DELAY, arg8: 0, arg16: 200, arg16b: 2000 });
    expect(validateConfig(ok)).toBeNull();

    const overMax = good();
    setStep(overMax, 1, 0, {
      type: MACRO_OP.DELAY,
      arg8: 0,
      arg16: 200,
      arg16b: MACRO_DELAY_MAX_MS + 1,
    });
    expect(validateConfig(overMax)).toEqual({
      code: FAULT.MACRO_ARG,
      offset: macroOffset(1, 0),
    });
  });

  it("refuses an upper bound that is not strictly above the lower one", () => {
    // A fixed wait has exactly one encoding: arg16b of 0. Equal bounds would be
    // a second spelling of the same thing, and an accepted config is canonical.
    for (const arg16b of [200, 199]) {
      const config = good();
      setStep(config, 1, 0, { type: MACRO_OP.DELAY, arg8: 0, arg16: 200, arg16b });
      expect(validateConfig(config)).toEqual({
        code: FAULT.MACRO_ARG,
        offset: macroOffset(1, 0),
      });
    }
  });

  it("refuses a second argument on an op that has no use for one", () => {
    // Only MACRO_DELAY reads arg16b. Keeping it zero everywhere else is the
    // same argument as validating the dead space, applied to a field.
    for (const type of [MACRO_OP.END, MACRO_OP.TAP, MACRO_OP.PRESS, MACRO_OP.CONSUMER]) {
      const config = good();
      setStep(config, 1, 0, { type, arg8: 0, arg16: 4, arg16b: 1 });
      expect(validateConfig(config)).toEqual({
        code: FAULT.MACRO_ARG,
        offset: macroOffset(1, 0),
      });
    }
  });

  it("still calls an unknown op an op problem, whatever it carries", () => {
    // The arg16b check is per-arm rather than up front precisely so this stays
    // MACRO_OP: the offset is what points a configurator at the cell, and the
    // code is what tells the user which half of it is wrong.
    const config = good();
    setStep(config, 0, 0, { type: 0x63, arg8: 0, arg16: 0, arg16b: 77 });
    expect(validateConfig(config)).toEqual({
      code: FAULT.MACRO_OP,
      offset: macroOffset(0, 0),
    });
  });

  it("validates the dead space past MACRO_END", () => {
    // Deliberate: an accepted config is canonical, so an editor that shortens a
    // macro cannot smuggle junk into steps the player never reaches.
    const config = good();
    setStep(config, 0, 0, { type: MACRO_OP.END, arg8: 0, arg16: 0 });
    setStep(config, 0, 5, { type: 0x63, arg8: 0, arg16: 0 });
    expect(validateConfig(config)).toEqual({
      code: FAULT.MACRO_OP,
      offset: macroOffset(0, 5),
    });
  });

  it("reports the first fault in the firmware's own order", () => {
    // Two problems, one in a binding and one in a macro. The firmware checks
    // bindings first, so that is the offset an ERR_INVALID would carry, and
    // this mirror has to agree or the app highlights the wrong thing.
    const config = good();
    setStep(config, 0, 0, { type: 0x63, arg8: 0, arg16: 0 });
    setCell(config, "key", 0, 0, { type: 99, arg8: 0, arg16: 0 });
    expect(validateConfig(config)).toEqual({
      code: FAULT.ACTION_TYPE,
      offset: cellOffset("key", 0, 0),
    });
  });

  it("checks bindings before the settings block", () => {
    const config = good();
    config[OFF.OFF_MIDI_CHANNEL] = 99;
    setCell(config, "sw", 1, 0, { type: 99, arg8: 0, arg16: 0 });
    expect(validateConfig(config)).toMatchObject({ code: FAULT.ACTION_TYPE });
  });

  it("checks the magic before the version", () => {
    const config = good();
    const view = new DataView(config.buffer);
    view.setUint32(OFF.OFF_MAGIC, CONFIG_MAGIC + 1, true);
    view.setUint16(OFF.OFF_VERSION, 99, true);
    expect(validateConfig(config)).toEqual({ code: FAULT.HEADER, offset: OFF.OFF_MAGIC });
  });
});
