import { describe, expect, it } from "vitest";
import { blankConfig, BLANK_SETTINGS } from "./blank";
import { ACTION, CONFIG_KEYS, CONFIG_SIZE, ENC_COUNT, MACRO_OP, MACRO_SLOTS, MODE_COUNT } from "../proto/constants";
import { getCell, getSettings, macroLength, TABLES } from "./cells";
import { validateConfig } from "./validate";

describe("blankConfig", () => {
  it("is a config the firmware would accept", () => {
    // The point of the whole thing: SLOT_WRITE runs config_validate(), so a
    // blank profile that does not validate could never be written anywhere.
    expect(blankConfig()).toHaveLength(CONFIG_SIZE);
    expect(validateConfig(blankConfig())).toBeNull();
  });

  it("binds nothing, in either layer", () => {
    const config = blankConfig();
    for (let mode = 0; mode < MODE_COUNT; mode++) {
      for (const table of TABLES) {
        const count = table === "key" ? CONFIG_KEYS : ENC_COUNT;
        for (let i = 0; i < count; i++) {
          expect(getCell(config, table, mode, i).type).toBe(ACTION.NONE);
        }
      }
    }
  });

  it("leaves every macro slot empty", () => {
    const config = blankConfig();
    for (let slot = 0; slot < MACRO_SLOTS; slot++) {
      expect(macroLength(config, slot)).toBe(0);
    }
    expect(MACRO_OP.END).toBe(0);
  });

  it("carries usable settings rather than zeros", () => {
    // Velocity 0 is a note-off, so an all-zero settings block would make the
    // first note anyone binds silent.
    expect(getSettings(blankConfig())).toEqual({ ...BLANK_SETTINGS });
    expect(BLANK_SETTINGS.midiVelocity).toBeGreaterThan(0);
  });

  it("is a fresh buffer each time", () => {
    const a = blankConfig();
    a[100] = 0xff;
    expect(blankConfig()[100]).toBe(0);
  });
});
