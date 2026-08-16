/**
 * The session, against a simulated board.
 *
 * This is where the app's own logic lives -- the working copy, dirty tracking
 * and the drift check -- as opposed to the protocol, which `client.contract`
 * covers. It runs with no DOM: `state.svelte.ts` is compiled by the Svelte
 * plugin like any other module, so runes work outside a component.
 */

import { describe, expect, it } from "vitest";
import { ACTION, CONFIG_SIZE, SLOT_NONE } from "./proto/constants";
import { Session } from "./state.svelte";
import { getCell, setCell } from "./config/cells";

async function connected(): Promise<Session> {
  const session = new Session();
  await session.connectMock();
  return session;
}

describe("connecting", () => {
  it("reads the config and both copies agree", async () => {
    const session = await connected();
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
    const session = await connected();
    expect(session.working).not.toBe(session.deviceCopy);
  });

  it("shows the board as running compiled defaults until a slot is loaded", async () => {
    const session = await connected();
    expect(session.info?.activeSlot).toBe(SLOT_NONE);
  });

  it("starts on the layer the board is actually in", async () => {
    const session = await connected();
    expect(session.viewMode).toBe(session.info?.activeMode);
  });

  it("reads the slot directory", async () => {
    const session = await connected();
    expect(session.slots).toHaveLength(session.info!.slotCount);
    expect(session.slots[0]).toMatchObject({ slot: 0, valid: false, isBoot: true });
  });
});

describe("editing", () => {
  it("goes dirty on an edit and clean again on revert", async () => {
    const session = await connected();
    session.editCell("key", 0, 0, { type: ACTION.KEY, arg8: 0, arg16: 0x04 });
    expect(session.dirty).toBe(true);
    expect(getCell(session.working!, "key", 0, 0).arg16).toBe(0x04);

    session.revert();
    expect(session.dirty).toBe(false);
    expect(session.working).toEqual(session.deviceCopy);
  });

  it("does not touch the device copy", async () => {
    const session = await connected();
    const before = session.deviceCopy!.slice();
    session.editCell("key", 1, 3, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(session.deviceCopy).toEqual(before);
  });

  it("is clean again if an edit is undone by hand", async () => {
    // dirty compares bytes, not "was edited", so putting a value back counts.
    const session = await connected();
    const original = getCell(session.working!, "key", 0, 0);
    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(session.dirty).toBe(true);
    session.editCell("key", 0, 0, original);
    expect(session.dirty).toBe(false);
  });

  it("replaces the buffer rather than mutating it", async () => {
    // $state.raw only notifies on reassignment, so an in-place patch would edit
    // the config and leave the UI showing the old value.
    const session = await connected();
    const before = session.working;
    session.editCell("key", 0, 1, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(session.working).not.toBe(before);
  });
});

describe("drift detection", () => {
  it("says nothing changed when nothing has", async () => {
    const session = await connected();
    expect(await session.deviceChanged()).toBe(false);
  });

  it("ignores local edits -- it is about the board, not the working copy", async () => {
    const session = await connected();
    session.editCell("key", 0, 0, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    expect(await session.deviceChanged()).toBe(false);
  });

  it("notices when something else changes the board", async () => {
    // Stands in for someone typing `bind` at the CDC console while the app is
    // open. One frame catches it: READ_BEGIN returns a CRC without sending the
    // config.
    const session = await connected();
    const client = session.client!;
    const edited = session.deviceCopy!.slice();
    setCell(edited, "key", 0, 2, { type: ACTION.NONE, arg8: 0, arg16: 0 });
    await client.writeConfig(edited);
    await client.apply();

    expect(await session.deviceChanged()).toBe(true);
    await session.reload();
    expect(await session.deviceChanged()).toBe(false);
  });
});

describe("disconnecting", () => {
  it("forgets everything", async () => {
    const session = await connected();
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
