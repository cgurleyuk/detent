/**
 * The session, against a simulated board.
 *
 * This is where the app's own logic lives -- the working copy, dirty tracking
 * and the drift check -- as opposed to the protocol, which `client.contract`
 * covers. It runs with no DOM: `state.svelte.ts` is compiled by the Svelte
 * plugin like any other module, so runes work outside a component.
 */

import { describe, expect, it } from "vitest";
import { ACTION, CONFIG_SIZE, FAULT, MACRO_OP, OFF, SLOT_NONE } from "./proto/constants";
import { MockDevice } from "./proto/mock";
import { Session } from "./state.svelte";
import { cellOffset, getCell, readMacro, setCell, setStep } from "./config/cells";

/** A session on a simulated board, plus the board itself -- so a test can set
 *  the things a real one decides for itself, like a held key. */
async function connected(): Promise<{ session: Session; device: MockDevice }> {
  const device = new MockDevice();
  const session = new Session();
  await session.connectMock(device);
  return { session, device };
}

describe("connecting", () => {
  it("reads the config and both copies agree", async () => {
    const { session } = await connected();
    expect(session.status).toBe("connected");
    expect(session.isMock).toBe(true);
    expect(session.working).toHaveLength(CONFIG_SIZE);
    expect(session.working).toEqual(session.deviceCopy);
    expect(session.dirty).toBe(false);
    expect(session.error).toBeNull();
  });

  it("holds two independent buffers", async () => {
    // If these ever aliased, an edit would silently update deviceCopy too and
    // dirty tracking would never fire.
    const { session } = await connected();
    expect(session.working).not.toBe(session.deviceCopy);
  });

  it("shows the board as running compiled defaults until a slot is loaded", async () => {
    const { session } = await connected();
    expect(session.info?.activeSlot).toBe(SLOT_NONE);
  });

  it("starts on the layer the board is actually in", async () => {
    const { session } = await connected();
    expect(session.viewMode).toBe(session.info?.activeMode);
  });

  it("reads the slot directory", async () => {
    const { session } = await connected();
    expect(session.slots).toHaveLength(session.info!.slotCount);
    expect(session.slots[0]).toMatchObject({ slot: 0, valid: false, isBoot: true });
  });
});

describe("editing", () => {
  it("goes dirty on an edit and clean again on revert", async () => {
    const { session } = await connected();
    session.editCell("key", 0, 0, { type: ACTION.KEY, arg8: 0, arg16: 0x04 });
    expect(session.dirty).toBe(true);
    expect(getCell(session.working!, "key", 0, 0).arg16).toBe(0x04);

    session.revert();
    expect(session.dirty).toBe(false);
    expect(session.working).toEqual(session.deviceCopy);
  });

  it("does not touch the device copy", async () => {
    const { session } = await connected();
    const before = session.deviceCopy!.slice();
    session.editCell("key", 1, 3, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(session.deviceCopy).toEqual(before);
  });

  it("is clean again if an edit is undone by hand", async () => {
    // dirty compares bytes, not "was edited", so putting a value back counts.
    const { session } = await connected();
    const original = getCell(session.working!, "key", 0, 0);
    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(session.dirty).toBe(true);
    session.editCell("key", 0, 0, original);
    expect(session.dirty).toBe(false);
  });

  it("replaces the buffer rather than mutating it", async () => {
    // $state.raw only notifies on reassignment, so an in-place patch would edit
    // the config and leave the UI showing the old value.
    const { session } = await connected();
    const before = session.working;
    session.editCell("key", 0, 1, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(session.working).not.toBe(before);
  });
});

describe("drift detection", () => {
  it("says nothing changed when nothing has", async () => {
    const { session } = await connected();
    expect(await session.deviceChanged()).toBe(false);
  });

  it("ignores local edits -- it is about the board, not the working copy", async () => {
    const { session } = await connected();
    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(await session.deviceChanged()).toBe(false);
  });

  it("notices when something else changes the board", async () => {
    // Stands in for someone typing `bind` at the CDC console while the app is
    // open. One frame catches it: READ_BEGIN returns a CRC without sending the
    // config.
    const { session } = await connected();
    const client = session.client!;
    const edited = session.deviceCopy!.slice();
    setCell(edited, "key", 0, 2, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    await client.writeConfig(edited);
    await client.apply();

    expect(await session.deviceChanged()).toBe(true);
    await session.reload();
    expect(await session.deviceChanged()).toBe(false);
  });

  it("notices a profile switch made at the board, and says which slot", async () => {
    // Stands in for a key bound to `slot`: the board loads another profile and
    // the protocol never says so, because it only ever answers questions.
    const { session } = await connected();
    const client = session.client!;
    await client.save(1);
    await client.load(1);

    expect(session.drift).toBe(false);
    await session.refreshStatus();
    expect(session.drift).toBe(true);
    expect(session.driftSlot).toBe(1);

    await session.reload();
    expect(session.drift).toBe(false);
    expect(session.driftSlot).toBeNull();
  });

  it("does not cry drift when the slot has not moved", async () => {
    const { session } = await connected();
    await session.refreshStatus();
    expect(session.drift).toBe(false);
    expect(session.driftSlot).toBeNull();
  });
});

describe("writing to the board", () => {
  /** The roadmap's "done when": a key's action changed from the GUI and put on
   *  the board. */
  it("applies an edit and comes back clean", async () => {
    const { session } = await connected();
    session.editCell("key", 0, 0, { type: ACTION.KEY, arg8: 0x02, arg16: 0x1e });
    expect(session.dirty).toBe(true);

    expect(await session.writeToDevice()).toBe(true);
    expect(session.dirty).toBe(false);
    expect(session.error).toBeNull();

    // Not just "the app thinks so" -- re-read it off the device.
    await session.reload();
    expect(getCell(session.working!, "key", 0, 0)).toEqual({
      type: ACTION.KEY,
      arg8: 0x02,
      arg16: 0x1e,
    });
  });

  it("changes nothing else on the board", async () => {
    const { session } = await connected();
    const before = session.deviceCopy!.slice();
    session.editCell("cw", 1, 0, { type: ACTION.MIDI_CC, arg8: 20, arg16: 4 });
    await session.writeToDevice();
    await session.reload();

    // Every byte that moved must lie inside the one cell that was edited. Not
    // "exactly four bytes" -- an edit that leaves the type and the high half of
    // arg16 alone changes fewer, and that is fine. What matters is that nothing
    // outside the cell moved.
    const cell = cellOffset("cw", 1, 0);
    const differing = [...session.deviceCopy!].flatMap((b, i) => (b === before[i] ? [] : [i]));
    expect(differing.length).toBeGreaterThan(0);
    expect(differing.every((i) => i >= cell && i < cell + 4)).toBe(true);
  });

  it("refuses to write over a change made at the console, until told twice", async () => {
    const { session } = await connected();

    // Someone edits the board behind the app's back.
    const client = session.client!;
    const elsewhere = session.deviceCopy!.slice();
    setCell(elsewhere, "key", 0, 5, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    await client.writeConfig(elsewhere);
    await client.apply();

    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(await session.writeToDevice()).toBe(false);
    expect(session.drift).toBe(true);
    expect(session.dirty).toBe(true); // the edit is still there to keep or discard

    // The board still has the console's edit, not the app's.
    await session.reload();
    expect(getCell(session.working!, "key", 0, 5).type).toBe(ACTION.NONE);
  });

  it("overwrites when forced", async () => {
    const { session } = await connected();
    const client = session.client!;
    const elsewhere = session.deviceCopy!.slice();
    setCell(elsewhere, "key", 0, 5, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    await client.writeConfig(elsewhere);
    await client.apply();

    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(await session.writeToDevice()).toBe(false);
    expect(await session.writeToDevice(true)).toBe(true);
    expect(session.drift).toBe(false);
    expect(session.dirty).toBe(false);
  });

  it("points at the cell the board rejected", async () => {
    const { session } = await connected();
    // Bypass editCell, which cannot produce an invalid type, to simulate a
    // config that only the device gets to refuse.
    const broken = session.working!.slice();
    setCell(broken, "key", 1, 7, { type: 99, arg8: 0, arg16: 0 });
    session.working = broken;

    expect(await session.writeToDevice()).toBe(false);
    expect(session.fault?.where).toMatchObject({
      kind: "binding",
      table: "key",
      mode: 1,
      index: 7,
    });
    expect(session.fault?.text).toBe("action type");
    expect(session.error).toContain("r1c3");
  });

  it("locates a rejected macro step too", async () => {
    const { session } = await connected();
    const broken = session.working!.slice();
    setStep(broken, 3, 2, { type: 0x63, arg8: 0, arg16: 0 });
    session.working = broken;

    await session.writeToDevice();
    expect(session.fault?.where).toMatchObject({ kind: "macro", slot: 3, step: 2 });
  });

  it("locates a rejected reserved byte", async () => {
    const { session } = await connected();
    const broken = session.working!.slice();
    broken[OFF.OFF_RESERVED + 3] = 1;
    session.working = broken;

    await session.writeToDevice();
    expect(session.fault?.where.kind).toBe("reserved");
  });

  it("explains a busy board instead of showing a status code", async () => {
    const { session, device } = await connected();
    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    device.inputIdle = false; // stand in for a held key

    expect(await session.writeToDevice()).toBe(false);
    expect(session.error).toMatch(/busy/i);
    expect(session.error).toMatch(/let go/i);
    expect(session.dirty).toBe(true); // the edit survives, to retry
  });

  it("flags a config the local mirror would refuse, before sending it", async () => {
    const { session } = await connected();
    expect(session.localFault).toBeNull();

    const broken = session.working!.slice();
    setCell(broken, "key", 0, 0, { type: ACTION.KEY, arg8: 0, arg16: 0x11e });
    session.working = broken;

    expect(session.localFault).toEqual({
      code: FAULT.ACTION_ARG,
      offset: OFF.OFF_KEY,
    });
  });
});

describe("saving to a slot", () => {
  it("persists the running config and marks the slot valid", async () => {
    const { session } = await connected();
    session.editCell("key", 0, 0, { type: ACTION.KEY, arg8: 0, arg16: 0x05 });
    await session.writeToDevice();

    expect(await session.saveToSlot(2)).toBe(true);
    expect(session.slots[2]).toMatchObject({ valid: true, isActive: true, seq: 1 });
    expect(session.info?.activeSlot).toBe(2);
  });

  it("survives being overwritten and loaded back", async () => {
    const { session } = await connected();
    const original = session.deviceCopy!.slice();
    await session.saveToSlot(1);

    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    await session.writeToDevice();
    expect(session.deviceCopy).not.toEqual(original);

    await session.client!.load(1);
    await session.reload();
    expect(session.deviceCopy).toEqual(original);
  });

  it("reports a board that cannot write to flash", async () => {
    const { session, device } = await connected();
    device.storageOk = false;
    expect(await session.saveToSlot(0)).toBe(false);
    expect(session.error).toMatch(/cannot write to flash/i);
  });
});

describe("macros", () => {
  it("edits a macro slot and writes it to the board", async () => {
    const { session } = await connected();
    const steps = [
      { type: MACRO_OP.TAP, arg8: 0, arg16: 0x0b, arg16b: 0 },
      { type: MACRO_OP.DELAY, arg8: 0, arg16: 200, arg16b: 0 },
      { type: MACRO_OP.TAP, arg8: 0x02, arg16: 0x0c, arg16b: 0 },
    ];
    session.editMacro(7, steps);
    expect(session.dirty).toBe(true);

    expect(await session.writeToDevice()).toBe(true);
    await session.reload();
    expect(readMacro(session.working!, 7)).toEqual(steps);
  });

  it("round-trips a random wait through the device", async () => {
    // The whole point of the v3 format: both ends of the range have to survive
    // a write and a read back, byte for byte.
    const { session } = await connected();
    const steps = [
      { type: MACRO_OP.TAP, arg8: 0, arg16: 0x0b, arg16b: 0 },
      { type: MACRO_OP.DELAY, arg8: 0, arg16: 200, arg16b: 2000 },
    ];
    session.editMacro(6, steps);

    expect(await session.writeToDevice()).toBe(true);
    await session.reload();
    expect(readMacro(session.working!, 6)).toEqual(steps);
  });

  it("rejects an upper bound that is not above the lower one", async () => {
    // A fixed wait has exactly one encoding -- arg16b of 0 -- so an upper bound
    // at or below the lower one is a rejection rather than a second spelling.
    const { session } = await connected();
    const broken = session.working!.slice();
    setStep(broken, 2, 0, { type: MACRO_OP.DELAY, arg8: 0, arg16: 500, arg16b: 500 });
    session.working = broken;

    expect(await session.writeToDevice()).toBe(false);
    expect(session.fault?.where).toMatchObject({ kind: "macro", slot: 2, step: 0 });
    expect(session.fault?.text).toBe("macro argument");
  });

  it("rejects a range whose top is over the maximum", async () => {
    const { session } = await connected();
    const broken = session.working!.slice();
    setStep(broken, 2, 0, { type: MACRO_OP.DELAY, arg8: 0, arg16: 500, arg16b: 60000 });
    session.working = broken;

    expect(await session.writeToDevice()).toBe(false);
    expect(session.fault?.where).toMatchObject({ kind: "macro", slot: 2, step: 0 });
  });

  it("rejects a second argument on a step that has no use for one", async () => {
    // arg16b belongs to MACRO_DELAY alone. Refusing it elsewhere is what keeps
    // the field clean for whatever wants it next.
    const { session } = await connected();
    const broken = session.working!.slice();
    setStep(broken, 3, 0, { type: MACRO_OP.TAP, arg8: 0, arg16: 0x04, arg16b: 1 });
    session.working = broken;

    expect(await session.writeToDevice()).toBe(false);
    expect(session.fault?.where).toMatchObject({ kind: "macro", slot: 3, step: 0 });
    expect(session.fault?.text).toBe("macro argument");
  });

  it("shortening a macro leaves no trace of the longer one", async () => {
    const { session } = await connected();
    session.editMacro(1, Array.from({ length: 8 }, () => ({ type: MACRO_OP.TAP, arg8: 0, arg16: 4 })));
    await session.writeToDevice();

    session.editMacro(1, [{ type: MACRO_OP.TAP, arg8: 0, arg16: 4 }]);
    expect(await session.writeToDevice()).toBe(true);
    await session.reload();
    expect(readMacro(session.working!, 1)).toHaveLength(1);
  });

  it("rejects a delay the firmware would refuse, and says where", async () => {
    const { session } = await connected();
    // Past editMacro, which cannot produce this through the UI.
    const broken = session.working!.slice();
    setStep(broken, 2, 1, { type: MACRO_OP.DELAY, arg8: 0, arg16: 60000 });
    session.working = broken;

    expect(await session.writeToDevice()).toBe(false);
    expect(session.fault?.where).toMatchObject({ kind: "macro", slot: 2, step: 1 });
    expect(session.fault?.text).toBe("macro argument");
  });

  it("clears a slot", async () => {
    const { session } = await connected();
    session.editMacro(4, [{ type: MACRO_OP.TAP, arg8: 0, arg16: 4 }]);
    session.editMacro(4, []);
    expect(readMacro(session.working!, 4)).toEqual([]);
  });
});

describe("slot management", () => {
  it("loads a slot over the live config and re-reads it", async () => {
    const { session } = await connected();
    const original = session.deviceCopy!.slice();
    await session.saveToSlot(0);

    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    await session.writeToDevice();

    expect(await session.loadSlot(0)).toBe(true);
    // Both copies follow the board, not the edit that was overwritten.
    expect(session.deviceCopy).toEqual(original);
    expect(session.working).toEqual(original);
    expect(session.dirty).toBe(false);
  });

  it("makes a slot the boot slot", async () => {
    const { session } = await connected();
    await session.saveToSlot(3);
    expect(await session.useSlot(3)).toBe(true);
    expect(session.info?.bootSlot).toBe(3);
    expect(session.slots[3]).toMatchObject({ isBoot: true, isActive: true });
    expect(session.slots[0]!.isBoot).toBe(false);
  });

  it("explains why an empty slot cannot become the boot slot", async () => {
    const { session } = await connected();
    expect(await session.useSlot(2)).toBe(false);
    expect(session.error).toMatch(/holds nothing/i);
    expect(session.error).toMatch(/compiled defaults/i);
  });

  it("erases a slot without disturbing the running config", async () => {
    const { session } = await connected();
    await session.saveToSlot(1);
    const running = session.deviceCopy!.slice();

    expect(await session.eraseSlot(1)).toBe(true);
    expect(session.slots[1]).toMatchObject({ valid: false, seq: 0 });
    expect(session.deviceCopy).toEqual(running);
  });

  it("renames a slot, and the name is not part of the config", async () => {
    const { session } = await connected();
    const before = session.deviceCopy!.slice();
    expect(await session.renameSlot(2, "midi")).toBe(true);
    expect(session.slots[2]!.name).toBe("midi");
    // The label lives in the directory sector, so the config is untouched.
    expect(session.deviceCopy).toEqual(before);
  });

  it("restores the compiled defaults in RAM, leaving flash alone", async () => {
    const { session } = await connected();
    const defaults = session.deviceCopy!.slice();

    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    await session.writeToDevice();
    const edited = session.deviceCopy!.slice();
    await session.saveToSlot(0);

    expect(await session.restoreDefaults()).toBe(true);
    expect(session.deviceCopy).toEqual(defaults);
    // The slot still holds what was saved.
    expect(session.slots[0]).toMatchObject({ valid: true });
    await session.loadSlot(0);
    expect(session.deviceCopy).toEqual(edited);
  });

  it("refuses every slot verb on a board that cannot use flash", async () => {
    const { session, device } = await connected();
    device.storageOk = false;
    expect(await session.saveToSlot(0)).toBe(false);
    expect(await session.eraseSlot(0)).toBe(false);
    expect(await session.renameSlot(0, "x")).toBe(false);
    expect(session.error).toMatch(/cannot write to flash/i);
  });

  it("keeps the slot list in step after every verb", async () => {
    const { session } = await connected();
    await session.saveToSlot(1);
    expect(session.slots[1]!.valid).toBe(true);
    await session.renameSlot(1, "keys");
    expect(session.slots[1]!.name).toBe("keys");
    await session.eraseSlot(1);
    expect(session.slots[1]).toMatchObject({ valid: false, name: "keys" });
  });
});

describe("disconnecting", () => {
  it("forgets everything", async () => {
    const { session } = await connected();
    await session.disconnect();
    expect(session.status).toBe("disconnected");
    expect(session.working).toBeNull();
    expect(session.deviceCopy).toBeNull();
    expect(session.info).toBeNull();
    expect(session.slots).toEqual([]);
    expect(session.client).toBeNull();
  });

  it("reports a failed connection instead of throwing", async () => {
    const session = new Session();
    // No WebHID in this environment, so connect() cannot get a device.
    await session.connect();
    expect(session.status).toBe("disconnected");
    expect(session.error).toBeTruthy();
  });
});
