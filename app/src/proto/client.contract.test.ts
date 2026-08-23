/**
 * The contract test: `DetentClient` against `MockDevice`, through the same
 * assertions `scripts/detent_proto.py selftest` makes against real firmware.
 *
 * This is what makes the mock worth having. Passing here does not prove the
 * firmware is right -- `selftest` on hardware does that -- but it proves the
 * client and the mock agree with each other about the contract `selftest`
 * describes, so a UI built on the mock will behave the same way against a
 * board. Every refusal below is one `selftest` also provokes.
 *
 * Known limit, worth stating rather than discovering later: the mock and the
 * client share `crc32.ts` and `validate.ts`, so nothing here can catch either
 * of those diverging from the firmware. They would simply be wrong in the same
 * way on both sides and every test below would still pass. What covers them
 * instead is `crc32.test.ts`, which pins the CRC to published check vectors
 * rather than to the mock, and `validate.test.ts`, whose expected fault codes
 * and offsets are transcribed from `firmware/src/config.c` by hand. Beyond
 * that it takes hardware.
 */

import { beforeEach, describe, expect, it } from "vitest";
import {
  ACTION,
  BOARD,
  BOARD_NAME,
  CAP,
  CHUNKS,
  CMD,
  CONFIG_MAGIC,
  CONFIG_SIZE,
  CONFIG_VERSION,
  DATA_SIZE,
  FAULT,
  INFO_OFF,
  MACRO_OP,
  OFF,
  PROTO_VERSION,
  STATE,
  STATUS,
  STEP_SIZE,
  STORAGE_SLOTS,
} from "./constants";
import { cellOffset, getHeader, macroOffset, setCell, setStep } from "../config/cells";
import { DetentClient, ProtoError, TimeoutError, decodeInfo, hasCap } from "./client";
import { MockDevice } from "./mock";
import { crc32 } from "./crc32";

let device: MockDevice;
let client: DetentClient;

beforeEach(() => {
  device = new MockDevice();
  client = new DetentClient(device);
});

/** Assert that `run` is refused with exactly `status`. */
async function refuses(status: number, run: () => Promise<unknown>): Promise<ProtoError> {
  try {
    await run();
  } catch (error) {
    expect(error, `expected ProtoError, got ${String(error)}`).toBeInstanceOf(ProtoError);
    expect((error as ProtoError).status).toBe(status);
    return error as ProtoError;
  }
  throw new Error("it was accepted");
}

describe("handshake", () => {
  it("reports what this app was built against", async () => {
    const info = await client.hello();
    expect(info.protoVersion).toBe(PROTO_VERSION);
    expect(info.configVersion).toBe(CONFIG_VERSION);
    expect(info.configSize).toBe(CONFIG_SIZE);
    expect(info.slotCount).toBe(STORAGE_SLOTS);
  });

  it("decodes the board id as hex", async () => {
    const info = await new DetentClient(new MockDevice({ boardId: "0011223344556677" })).hello();
    expect(info.boardId).toBe("0011223344556677");
  });

  it("describes the board, not just the unit", async () => {
    const info = await client.hello();
    expect(info.boardModel).toBe(BOARD.DETENT_REV_A);
    expect(info.boardName).toBe(BOARD_NAME);
    // rev A has switchless encoders and does not route the pads, so the enc_sw
    // cells are config bytes with no hardware behind them.
    expect(hasCap(info, CAP.ENC_SW)).toBe(false);
  });

  it("reports a capability the board does have", async () => {
    const withSw = new MockDevice();
    withSw.boardCaps = CAP.ENC_SW;
    expect(hasCap(await new DetentClient(withSw).hello(), CAP.ENC_SW)).toBe(true);
  });

  it("reads an unknown board out of a payload that predates the field", async () => {
    // What a PROTO_VERSION 1 firmware sends: everything through board_id and
    // nothing after it. Absent must read as "unknown, nothing optional", never
    // as garbage or a throw -- the fields were appended precisely so this works.
    const legacy = new Uint8Array(INFO_OFF.board_model);
    const info = decodeInfo(legacy);
    expect(info.boardModel).toBe(0);
    expect(info.boardCaps).toBe(0);
    expect(info.boardName).toBe("");
    expect(hasCap(info, CAP.ENC_SW)).toBe(false);
  });

  it("resets a transfer unconditionally -- it is the resync primitive", async () => {
    await client.readBegin();
    expect(device.state).toBe(STATE.READING);
    await client.hello();
    expect(device.state).toBe(STATE.IDLE);
  });

  it("STATUS does not reset a transfer", async () => {
    await client.readBegin();
    await client.status();
    expect(device.state).toBe(STATE.READING);
  });
});

describe("reading", () => {
  it("assembles the right size and a real header", async () => {
    const config = await client.readConfig();
    expect(config).toHaveLength(CONFIG_SIZE);
    expect(getHeader(config)).toEqual({
      magic: CONFIG_MAGIC,
      version: CONFIG_VERSION,
      size: CONFIG_SIZE,
    });
  });

  it("is byte-identical when read twice", async () => {
    const first = await client.readConfig();
    expect(await client.readConfig()).toEqual(first);
  });

  it("matches the CRC READ_BEGIN declared", async () => {
    const { crc, size } = await client.readBegin();
    expect(size).toBe(CONFIG_SIZE);
    // readConfig checks this internally; asserting it here is what makes a
    // silent CRC-variant mismatch impossible to miss.
    expect(crc32(await client.readConfig())).toBe(crc);
  });

  it("takes exactly CHUNKS chunks", async () => {
    device.log.length = 0;
    await client.readConfig();
    const chunks = device.log.filter((f) => f.cmd === CMD.READ_CHUNK);
    expect(chunks).toHaveLength(CHUNKS);
    expect(chunks.at(-1)!.arg).toBe(CHUNKS - 1);
  });

  it("serves chunks out of order and repeatedly -- it is a frozen snapshot", async () => {
    await client.readBegin();
    const third = await client.request("read_chunk", CMD.READ_CHUNK, { arg: 3 });
    const first = await client.request("read_chunk", CMD.READ_CHUNK, { arg: 0 });
    const thirdAgain = await client.request("read_chunk", CMD.READ_CHUNK, { arg: 3 });
    expect(third.data).toEqual(thirdAgain.data);
    expect(first.arg).toBe(0);
  });
});

describe("refusals", () => {
  it("refuses an undersized WRITE_BEGIN", async () => {
    await refuses(STATUS.ERR_SIZE, () =>
      client.request("write_begin", CMD.WRITE_BEGIN, { arg: 2000, data: new Uint8Array(4) }),
    );
  });

  it("refuses APPLY with nothing staged", async () => {
    await refuses(STATUS.ERR_SEQUENCE, () => client.apply());
  });

  it("refuses an unknown command", async () => {
    await refuses(STATUS.ERR_CMD, () =>
      client.request("hello", CMD.HELLO, { rawCmd: 0x7f }),
    );
  });

  it("refuses non-zero reserved flags rather than ignoring them", async () => {
    // A field that is merely ignored gets used by a future host and silently
    // means nothing on an old device.
    await refuses(STATUS.ERR_FLAGS, () =>
      client.request("status", CMD.STATUS, { flags: 1 }),
    );
  });

  it("refuses a slot past the end", async () => {
    await refuses(STATUS.ERR_ARG, () => client.save(STORAGE_SLOTS + 5));
    await refuses(STATUS.ERR_ARG, () => client.slotInfo(STORAGE_SLOTS));
  });

  it("refuses a skipped write chunk", async () => {
    const config = await client.readConfig();
    await client.request("write_begin", CMD.WRITE_BEGIN, {
      arg: CONFIG_SIZE,
      data: new Uint8Array(4),
    });
    await client.request("write_chunk", CMD.WRITE_CHUNK, {
      arg: 0,
      data: config.subarray(0, DATA_SIZE),
    });
    await refuses(STATUS.ERR_SEQUENCE, () =>
      client.request("write_chunk", CMD.WRITE_CHUNK, {
        arg: 2,
        data: config.subarray(2 * DATA_SIZE, 3 * DATA_SIZE),
      }),
    );
  });

  it("refuses a read interleaved into a write", async () => {
    const config = await client.readConfig();
    await client.request("write_begin", CMD.WRITE_BEGIN, {
      arg: CONFIG_SIZE,
      data: new Uint8Array(4),
    });
    await client.request("write_chunk", CMD.WRITE_CHUNK, {
      arg: 0,
      data: config.subarray(0, DATA_SIZE),
    });
    // A BEGIN verb always seizes the buffer, abandoning whatever was in it.
    await client.readBegin();
    await refuses(STATUS.ERR_SEQUENCE, () =>
      client.request("write_chunk", CMD.WRITE_CHUNK, {
        arg: 1,
        data: config.subarray(DATA_SIZE, 2 * DATA_SIZE),
      }),
    );
    await client.abort();
  });

  it("refuses a payload that fails its CRC, and keeps the old config", async () => {
    const before = await client.readConfig();
    await client.writeConfig(before, 0xdeadbeef);
    await refuses(STATUS.ERR_CRC, () => client.apply());
    expect(await client.readConfig()).toEqual(before);
  });

  it("refuses a read chunk index past the end", async () => {
    await client.readBegin();
    await refuses(STATUS.ERR_ARG, () =>
      client.request("read_chunk", CMD.READ_CHUNK, { arg: CHUNKS }),
    );
  });

  it("refuses a continuation verb at the wrong moment without losing the transfer", async () => {
    // One stray frame must not cost a host the chunks it already sent.
    await client.readBegin();
    await refuses(STATUS.ERR_SEQUENCE, () =>
      client.request("write_chunk", CMD.WRITE_CHUNK, { arg: 0, data: new Uint8Array(DATA_SIZE) }),
    );
    expect(device.state).toBe(STATE.READING);
    const chunk = await client.request("read_chunk", CMD.READ_CHUNK, { arg: 0 });
    expect(chunk.len).toBe(DATA_SIZE);
  });
});

describe("rejection names the offending byte", () => {
  /*
   * The offset is the whole reason config_fault_t exists: it is how a
   * configurator points at the cell the user got wrong. Each case names the
   * exact byte, and `cells.locate()` is what turns it back into a control.
   */
  const cases: [string, (config: Uint8Array) => number, number][] = [
    [
      "an unknown action type",
      (c) => {
        setCell(c, "key", 0, 0, { type: 99, arg8: 0, arg16: 0 });
        return cellOffset("key", 0, 0);
      },
      FAULT.ACTION_TYPE,
    ],
    [
      "a keycode above 0xFF",
      (c) => {
        setCell(c, "key", 0, 0, { type: ACTION.KEY, arg8: 0, arg16: 0x11e });
        return cellOffset("key", 0, 0);
      },
      FAULT.ACTION_ARG,
    ],
    [
      "a non-zero reserved byte",
      (c) => {
        c[OFF.OFF_RESERVED] = 1;
        return OFF.OFF_RESERVED;
      },
      FAULT.RESERVED,
    ],
    [
      "an unknown macro op",
      (c) => {
        setStep(c, 0, 0, { type: 0x63, arg8: 0, arg16: 0 });
        return macroOffset(0, 0);
      },
      FAULT.MACRO_OP,
    ],
    [
      "a random wait whose top is not above its bottom",
      (c) => {
        setStep(c, 0, 0, { type: MACRO_OP.DELAY, arg8: 0, arg16: 500, arg16b: 500 });
        return macroOffset(0, 0);
      },
      FAULT.MACRO_ARG,
    ],
    [
      "an out-of-range setting",
      (c) => {
        c[OFF.OFF_MIDI_CHANNEL] = 99;
        return OFF.OFF_MIDI_CHANNEL;
      },
      FAULT.SETTING,
    ],
  ];

  for (const [what, mutate, code] of cases) {
    it(`rejects ${what}, at its own offset`, async () => {
      const config = await client.readConfig();
      const offset = mutate(config);
      await client.writeConfig(config);
      const error = await refuses(STATUS.ERR_INVALID, () => client.apply());
      expect(error.fault).toEqual({ code, offset });
    });
  }

  it("leaves the live config untouched after a rejection", async () => {
    const before = await client.readConfig();
    const broken = before.slice();
    setCell(broken, "key", 0, 0, { type: 99, arg8: 0, arg16: 0 });
    await client.writeConfig(broken);
    await refuses(STATUS.ERR_INVALID, () => client.apply());
    expect(await client.readConfig()).toEqual(before);
  });
});

describe("the round trip", () => {
  it("writes, applies and reads back byte-identically", async () => {
    const before = await client.readConfig();
    const edited = before.slice();
    setCell(edited, "key", 0, 0, { type: ACTION.KEY, arg8: 0x02, arg16: 0x1e });

    await client.writeConfig(edited);
    await client.apply();

    const after = await client.readConfig();
    expect(after).toEqual(edited);
    expect(after).not.toEqual(before);
  });

  it("changes only the bytes that were edited", async () => {
    const before = await client.readConfig();
    const edited = before.slice();
    setStep(edited, 4, 0, { type: MACRO_OP.TAP, arg8: 0, arg16: 0x04 });

    await client.writeConfig(edited);
    await client.apply();
    const after = await client.readConfig();

    const differing = [...after].flatMap((b, i) => (b === before[i] ? [] : [i]));
    const base = macroOffset(4, 0);
    expect(differing.every((i) => i >= base && i < base + STEP_SIZE)).toBe(true);
  });

  it("clears the staged buffer after a successful apply", async () => {
    const config = await client.readConfig();
    await client.writeConfig(config);
    await client.apply();
    expect(device.state).toBe(STATE.IDLE);
    // A second apply has nothing to commit.
    await refuses(STATUS.ERR_SEQUENCE, () => client.apply());
  });
});

describe("busy and storage gates", () => {
  it("refuses APPLY while an input is held", async () => {
    const config = await client.readConfig();
    await client.writeConfig(config);
    device.inputIdle = false;
    await refuses(STATUS.ERR_BUSY, () => client.apply());
  });

  it("refuses the flash verbs while an input is held", async () => {
    device.inputIdle = false;
    await refuses(STATUS.ERR_BUSY, () => client.save(0));
    await refuses(STATUS.ERR_BUSY, () => client.erase(0));
    await refuses(STATUS.ERR_BUSY, () => client.name(0, "x"));
    await refuses(STATUS.ERR_BUSY, () => client.load(0));
    await refuses(STATUS.ERR_BUSY, () => client.defaults());
  });

  it("reports storage before busy, which is the firmware's order", async () => {
    // gate_flash() checks storage_available() first, so a board whose image has
    // grown into the config region says ERR_STORAGE even with a key held.
    device.storageOk = false;
    device.inputIdle = false;
    await refuses(STATUS.ERR_STORAGE, () => client.save(0));
  });

  it("surfaces both gates in STATUS, so the UI can explain itself", async () => {
    device.inputIdle = false;
    device.storageOk = false;
    const info = await client.status();
    expect(info.inputIdle).toBe(false);
    expect(info.storageOk).toBe(false);
  });
});

describe("slots", () => {
  it("starts empty, with slot 0 as the boot slot", async () => {
    const slot = await client.slotInfo(0);
    expect(slot).toMatchObject({ slot: 0, valid: false, isBoot: true, payloadSize: 0, seq: 0 });
  });

  it("refuses to load an empty slot", async () => {
    await refuses(STATUS.ERR_SLOT_EMPTY, () => client.load(1));
  });

  it("refuses to boot from an empty slot", async () => {
    // Pointing the boot slot at nothing would silently demote the board to
    // compiled defaults on the next power cycle.
    await refuses(STATUS.ERR_SLOT_EMPTY, () => client.use(2));
  });

  it("saves, reloads and survives an intervening edit", async () => {
    const original = await client.readConfig();
    await client.save(1);

    const edited = original.slice();
    setCell(edited, "key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    await client.writeConfig(edited);
    await client.apply();
    expect(await client.readConfig()).toEqual(edited);

    await client.load(1);
    expect(await client.readConfig()).toEqual(original);
  });

  it("tracks valid, active, boot and seq", async () => {
    await client.save(2);
    let slot = await client.slotInfo(2);
    expect(slot).toMatchObject({ valid: true, isActive: true, isBoot: false, seq: 1 });
    expect(slot.payloadSize).toBe(CONFIG_SIZE);

    await client.save(2);
    expect((await client.slotInfo(2)).seq).toBe(2);

    await client.use(2);
    expect((await client.slotInfo(2)).isBoot).toBe(true);
    expect((await client.slotInfo(0)).isBoot).toBe(false);
  });

  it("names a slot, and truncates to the field width", async () => {
    await client.name(3, "midi");
    expect((await client.slotInfo(3)).name).toBe("midi");

    await client.name(3, "a name far longer than the field");
    expect((await client.slotInfo(3)).name).toHaveLength(16);
  });

  it("erases a slot back to empty", async () => {
    await client.save(1);
    await client.erase(1);
    expect(await client.slotInfo(1)).toMatchObject({ valid: false, seq: 0, payloadSize: 0 });
    await refuses(STATUS.ERR_SLOT_EMPTY, () => client.load(1));
  });
});

describe("defaults", () => {
  it("restores the compiled defaults without touching flash", async () => {
    const defaults = await client.readConfig();
    const edited = defaults.slice();
    setCell(edited, "key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    await client.writeConfig(edited);
    await client.apply();
    await client.save(0);

    await client.defaults();
    expect(await client.readConfig()).toEqual(defaults);
    // The slot still holds what was saved -- defaults is RAM only.
    expect(await client.slotInfo(0)).toMatchObject({ valid: true });
    await client.load(0);
    expect(await client.readConfig()).toEqual(edited);
  });
});

describe("sequencing", () => {
  it("echoes seq, and ignores a reply that does not match", async () => {
    // Load-bearing: without it, one timed-out request leaves its late answer in
    // the pipe and every reply after it is one frame out of phase.
    const info = await client.status();
    expect(info.protoVersion).toBe(PROTO_VERSION);

    let deliver: ((frame: Uint8Array) => void) | null = null;
    const stubborn = {
      label: "stubborn",
      setReceiver: (r: (frame: Uint8Array) => void) => {
        deliver = r;
      },
      send: async () => {
        // Answer with a seq nobody asked for, then never answer properly.
        const wrong = new Uint8Array(64);
        wrong[1] = 0xee;
        deliver?.(wrong);
      },
      close: async () => {},
    };
    const lonely = new DetentClient(stubborn);
    await expect(lonely.request("status", CMD.STATUS, { timeoutMs: 30 })).rejects.toBeInstanceOf(
      TimeoutError,
    );
  });

  it("times out rather than hanging when nothing answers", async () => {
    const silent = {
      label: "silent",
      setReceiver: () => {},
      send: async () => {},
      close: async () => {},
    };
    const stuck = new DetentClient(silent);
    await expect(stuck.request("status", CMD.STATUS, { timeoutMs: 20 })).rejects.toBeInstanceOf(
      TimeoutError,
    );
  });

  it("refuses a second request while one is in flight", async () => {
    const slow = new DetentClient(new MockDevice({ latencyMs: 50 }));
    const first = slow.status();
    await expect(slow.status()).rejects.toThrow(/still in flight/);
    await first;
  });

  it("recovers after a timeout, because HELLO resets everything", async () => {
    const slow = new MockDevice({ latencyMs: 40 });
    const flaky = new DetentClient(slow);
    await expect(flaky.request("status", CMD.STATUS, { timeoutMs: 5 })).rejects.toBeInstanceOf(
      TimeoutError,
    );
    slow.latency = 0;
    // The late answer to the timed-out request is still in flight; HELLO's
    // fresh seq is what makes the channel usable again.
    const info = await flaky.hello();
    expect(info.configSize).toBe(CONFIG_SIZE);
  });
});
