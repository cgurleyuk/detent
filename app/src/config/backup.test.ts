import { describe, expect, it } from "vitest";
import { ACTION, CONFIG_SIZE, MACRO_OP, OFF } from "../proto/constants";
import { mockDefaultConfig } from "../proto/mock";
import { setCell, writeMacro } from "./cells";
import { parseBackup, RestoreError, backupFilename, toBindCommands } from "./backup";
import { parseActionText } from "./grammar";

const good = () => mockDefaultConfig();

describe("parseBackup", () => {
  it("accepts a config and returns a copy", () => {
    const config = good();
    const restored = parseBackup(config);
    expect(restored).toEqual(config);
    // A copy, so editing the restored config cannot reach back into the file
    // buffer the caller still holds.
    expect(restored).not.toBe(config);
  });

  it("rejects a file of the wrong size before looking at anything else", () => {
    expect(() => parseBackup(new Uint8Array(100))).toThrow(RestoreError);
    expect(() => parseBackup(new Uint8Array(100))).toThrow(/not a config backup/i);
  });

  it("rejects the right size with the wrong magic", () => {
    const config = good();
    new DataView(config.buffer).setUint32(OFF.OFF_MAGIC, 0xdeadbeef, true);
    expect(() => parseBackup(config)).toThrow(/different firmware/i);
  });

  it("rejects a config from another version", () => {
    const config = good();
    new DataView(config.buffer).setUint16(OFF.OFF_VERSION, 99, true);
    expect(() => parseBackup(config)).toThrow(/different firmware/i);
  });

  it("rejects a file that is intact but semantically wrong", () => {
    // The container check would pass this; only config_validate catches it. A
    // restore has to run the same pass the device would, so the user gets a
    // sentence instead of an ERR_INVALID with a byte offset.
    const config = good();
    setCell(config, "key", 0, 0, { type: 99, arg8: 0, arg16: 0 });
    expect(() => parseBackup(config)).toThrow(/would be refused/i);
  });

  it("names the byte it objected to", () => {
    const config = good();
    config[OFF.OFF_RESERVED + 2] = 1;
    expect(() => parseBackup(config)).toThrow(new RegExp(`byte ${OFF.OFF_RESERVED + 2}`));
  });
});

describe("backupFilename", () => {
  it("carries the board and the moment, and the extension", () => {
    const name = backupFilename("e66038b713878e29", new Date("2026-08-17T01:02:03Z"));
    expect(name).toBe("detent-e66038b7-2026-08-17-01-02-03.detent");
  });

  it("names the profile when the bytes came from a slot", () => {
    // Four backups from one board on one day are otherwise indistinguishable.
    const name = backupFilename("e66038b713878e29", new Date("2026-08-17T01:02:03Z"), 2);
    expect(name).toBe("detent-e66038b7-slot2-2026-08-17-01-02-03.detent");
  });
});

describe("toBindCommands", () => {
  it("emits a bind line for every input in every layer", () => {
    const lines = toBindCommands(good())
      .split("\n")
      .filter((l) => l.startsWith("bind "));
    // 16 keys + 2 encoders x 3 actions, per mode, both modes.
    expect(lines).toHaveLength((16 + 2 * 3) * 2);
  });

  it("emits lines the grammar can parse back", () => {
    /*
     * This is the property that makes the export worth having: a dump has to be
     * re-typable. Each line is `bind <mode> <input> <spec>`, so dropping the
     * first three tokens must leave something parseActionText accepts.
     */
    for (const line of toBindCommands(good()).split("\n")) {
      if (!line.startsWith("bind ")) continue;
      const spec = line.split(/\s+/).slice(3).join(" ");
      expect(() => parseActionText(spec), line).not.toThrow();
    }
  });

  it("uses the console's names for inputs", () => {
    const text = toBindCommands(good());
    expect(text).toContain("bind 0 r0c0 ");
    expect(text).toContain("bind 0 e0cw ");
    expect(text).toContain("bind 1 e1sw ");
  });

  it("emits the settings block as set commands", () => {
    const text = toBindCommands(good());
    expect(text).toMatch(/^set mode \d+$/m);
    expect(text).toMatch(/^set ch \d+$/m);
    expect(text).toMatch(/^set vel \d+$/m);
    expect(text).toMatch(/^set ccrel \d+$/m);
  });

  it("collapses the padding formatAction adds for dumps", () => {
    // The spec is padded to line up in a dump; as a command that is just noise.
    for (const line of toBindCommands(good()).split("\n")) {
      if (line.startsWith("bind ")) expect(line).not.toMatch(/ {2}/);
    }
  });

  it("says which macros it could not carry, rather than dropping them silently", () => {
    // The console has no macro-editing command, so this export cannot express
    // one. Saying so is the difference between a limitation and a data loss.
    const config = good();
    writeMacro(config, 9, [{ type: MACRO_OP.TAP, arg8: 0, arg16: 0x04 }]);
    const text = toBindCommands(config);
    expect(text).toMatch(/macros in use, not reproducible here/);
    expect(text).toContain("9 (1 steps)");
    expect(text).toContain(".detent");
  });

  it("says nothing about macros when there are none", () => {
    const config = good();
    for (let slot = 0; slot < 16; slot++) writeMacro(config, slot, []);
    expect(toBindCommands(config)).not.toMatch(/macros in use/);
  });

  it("round-trips a specific binding", () => {
    const config = good();
    setCell(config, "key", 0, 3, { type: ACTION.KEY, arg8: 0x02, arg16: 0x1e });
    expect(toBindCommands(config)).toContain("bind 0 r0c3 key 0x02 0x1e");
  });

  it("describes a config of the expected size", () => {
    expect(good()).toHaveLength(CONFIG_SIZE);
  });
});
