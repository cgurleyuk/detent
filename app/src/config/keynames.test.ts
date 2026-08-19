import { describe, expect, it } from "vitest";
import {
  CONSUMER_GROUPS,
  KEY_GROUPS,
  consumerName,
  isModifierCode,
  isNamedKey,
  keyLabel,
  keyName,
  modifierPrefix,
  modsFromEvent,
  usageFromCode,
} from "./keynames";
import { validateAction } from "./validate";
import { ACTION } from "../proto/constants";

const keys = KEY_GROUPS.flatMap((g) => g.keys);
const consumers = CONSUMER_GROUPS.flatMap((g) => g.keys);

describe("the keyboard page", () => {
  it("lists every usage at most once", () => {
    const usages = keys.map((k) => k.usage);
    expect(new Set(usages).size).toBe(usages.length);
  });

  it("maps every `code` to exactly one usage", () => {
    const codes = keys.filter((k) => k.code).map((k) => k.code);
    expect(new Set(codes).size).toBe(codes.length);
  });

  it("only names usages the firmware would accept", () => {
    // A key action's arg16 is cast to uint8_t in the firmware, so a name for
    // anything above 0xff would offer a binding that silently truncates.
    for (const key of keys) {
      const cell = { type: ACTION.KEY, arg8: 0, arg16: key.usage };
      expect(validateAction(cell, 0), key.label).toBeNull();
    }
  });

  it("spot-checks the usages the console's help quotes", () => {
    expect(keyName(0x04)).toBe("a");
    expect(keyName(0x1e)).toBe("1");
    expect(keyName(0x27)).toBe("0");
    expect(keyName(0x28)).toBe("enter");
    expect(keyName(0x2c)).toBe("space");
    expect(keyName(0x3a)).toBe("f1");
    expect(keyName(0x50)).toBe("l arrow");
    expect(keyName(0xe0)).toBe("left ctrl");
  });

  it("keeps every label lower case", () => {
    // A stylistic rule, but one worth pinning: the labels go into a grid of
    // sixteen tiles, and one capitalised entry among them shows.
    for (const key of keys) expect(key.label, key.label).toBe(key.label.toLowerCase());
    for (const key of consumers) expect(key.label, key.label).toBe(key.label.toLowerCase());
  });

  it("falls back to hex for a usage it has no name for", () => {
    expect(isNamedKey(0xa5)).toBe(false);
    expect(keyName(0xa5)).toBe("0xa5");
  });

  it("round-trips code to usage for everything that has a code", () => {
    for (const key of keys) {
      if (key.code) expect(usageFromCode(key.code), key.code).toBe(key.usage);
    }
    expect(usageFromCode("NoSuchKey")).toBeUndefined();
  });

  it("knows which codes are modifiers, so a capture can wait for the real key", () => {
    expect(isModifierCode("ControlLeft")).toBe(true);
    expect(isModifierCode("MetaRight")).toBe(true);
    expect(isModifierCode("KeyC")).toBe(false);
    expect(isModifierCode("NoSuchKey")).toBe(false);
  });
});

describe("the consumer page", () => {
  it("lists every usage at most once", () => {
    const usages = consumers.map((k) => k.usage);
    expect(new Set(usages).size).toBe(usages.length);
  });

  it("stays inside the 16 bits the cell has", () => {
    for (const key of consumers) expect(key.usage).toBeLessThanOrEqual(0xffff);
  });

  it("names the four the firmware's defaults use", () => {
    expect(consumerName(0xe9)).toBe("volume up");
    expect(consumerName(0xea)).toBe("volume down");
    expect(consumerName(0xe2)).toBe("mute");
    expect(consumerName(0xb5)).toBe("next track");
  });
});

describe("modifiers", () => {
  it("names each bit by its initial", () => {
    expect(modifierPrefix(0x00)).toBe("");
    expect(modifierPrefix(0x01)).toBe("c+");
    expect(modifierPrefix(0x03)).toBe("cs+");
    expect(modifierPrefix(0x09)).toBe("cg+");
    expect(modifierPrefix(0x0f)).toBe("csag+");
  });

  it("folds the right-hand set onto the left", () => {
    // 0x10 is right ctrl, which types the same thing as left ctrl.
    expect(modifierPrefix(0x10)).toBe("c+");
    expect(modifierPrefix(0x11)).toBe("c+");
    expect(modifierPrefix(0x20)).toBe("s+");
  });

  it("builds a whole label", () => {
    expect(keyLabel(0x04, 0x00)).toBe("a");
    expect(keyLabel(0x04, 0x03)).toBe("cs+a");
    // Modifiers with no keycode: a key that is only an extra shift.
    expect(keyLabel(0x00, 0x09)).toBe("cg");
    expect(keyLabel(0x00, 0x00)).toBe("nothing");
  });

  it("reads a browser event's modifier flags as left-hand bits", () => {
    const event = { ctrlKey: true, shiftKey: false, altKey: true, metaKey: false };
    expect(modsFromEvent(event)).toBe(0x05);
    expect(
      modsFromEvent({ ctrlKey: false, shiftKey: false, altKey: false, metaKey: false }),
    ).toBe(0);
    expect(modsFromEvent({ ctrlKey: true, shiftKey: true, altKey: true, metaKey: true })).toBe(
      0x0f,
    );
  });
});
