/**
 * The app's session: what is connected, what the board has, what we are editing.
 *
 * A `.svelte.ts` module, which is what lets runes be used outside a component.
 *
 * The two config buffers are `$state.raw` rather than `$state`, and that is
 * load-bearing. Plain `$state` deep-proxies what you give it so that mutating a
 * property triggers an update; that is the wrong model for a 2264-byte payload
 * held as raw bytes. Instead every edit copies, patches the copy and reassigns,
 * and the reassignment is what the UI reacts to. A copy costs microseconds, and
 * in exchange `deviceCopy` can never be quietly mutated into agreeing with
 * `working` -- which is the bug that would break drift detection.
 */

import { DetentClient, type DeviceInfo, type SlotInfo } from "./proto/client";
import { crc32 } from "./proto/crc32";
import { MockDevice } from "./proto/mock";
import { TransportError, type Transport } from "./proto/transport";
import { requestDevice } from "./proto/webhid";
import { setCell, type Cell, type Table } from "./config/cells";

export type Connection = "disconnected" | "connecting" | "connected";

export class Session {
  /** Where the connection is in its lifecycle. */
  status = $state<Connection>("disconnected");
  /** The last thing that went wrong, for the banner. Cleared on any success. */
  error = $state<string | null>(null);
  /** True while a request is in flight, so buttons can disable themselves. */
  busy = $state(false);

  /** `proto_info_t` from the last HELLO or STATUS. */
  info = $state<DeviceInfo | null>(null);
  slots = $state<SlotInfo[]>([]);

  /** Exactly what the board last told us it has. Never edited. */
  deviceCopy = $state.raw<Uint8Array | null>(null);
  /** What the editor is changing. Written to the board only on demand. */
  working = $state.raw<Uint8Array | null>(null);

  /** Which binding layer the UI is showing. Independent of the board's own
   *  active mode -- looking at the MIDI layer must not switch the board into
   *  it. `info.activeMode` is what the board is actually doing. */
  viewMode = $state(0);

  /** True when this is a simulated device, so the UI can say so plainly rather
   *  than letting someone think they are editing hardware. */
  isMock = $state(false);

  #client: DetentClient | null = null;
  #transport: Transport | null = null;

  get client(): DetentClient | null {
    return this.#client;
  }

  /** Unsaved edits: the working copy differs from what the board has. */
  dirty = $derived.by(() => {
    const { working, deviceCopy } = this;
    if (!working || !deviceCopy) return false;
    if (working.length !== deviceCopy.length) return true;
    return !working.every((byte, i) => byte === deviceCopy[i]);
  });

  /* --- Connecting --------------------------------------------------------- */

  async connect(): Promise<void> {
    await this.#open(async () => {
      const transport = await requestDevice();
      if (!transport) throw new TransportError("no device chosen");
      return transport;
    }, false);
  }

  /** Open a simulated board. The whole app works against this, which is how it
   *  stays developable with no hardware. */
  async connectMock(): Promise<void> {
    await this.#open(async () => new MockDevice(), true);
  }

  async #open(make: () => Promise<Transport>, isMock: boolean): Promise<void> {
    this.status = "connecting";
    this.error = null;
    try {
      const transport = await make();
      const client = new DetentClient(transport);
      // HELLO is what actually establishes this is a detent -- VID and PID are
      // the stock Pico ones and identify every other Pico too. It also resets
      // any transfer left over from a previous session.
      const info = await client.hello();

      this.#transport = transport;
      this.#client = client;
      this.info = info;
      this.isMock = isMock;
      this.viewMode = info.activeMode;
      this.status = "connected";

      await this.reload();
      await this.refreshSlots();
    } catch (error) {
      await this.disconnect();
      this.error = describe(error);
    }
  }

  async disconnect(): Promise<void> {
    await this.#transport?.close().catch(() => {});
    this.#transport = null;
    this.#client = null;
    this.info = null;
    this.slots = [];
    this.deviceCopy = null;
    this.working = null;
    this.isMock = false;
    this.status = "disconnected";
  }

  /* --- Reading ------------------------------------------------------------ */

  /** Re-read the whole config, discarding local edits. */
  async reload(): Promise<void> {
    await this.#run(async (client) => {
      const config = await client.readConfig();
      this.deviceCopy = config;
      this.working = config.slice();
    });
  }

  async refreshStatus(): Promise<void> {
    await this.#run(async (client) => {
      this.info = await client.status();
    });
  }

  async refreshSlots(): Promise<void> {
    await this.#run(async (client) => {
      const count = this.info?.slotCount ?? 0;
      const slots: SlotInfo[] = [];
      for (let slot = 0; slot < count; slot++) {
        slots.push(await client.slotInfo(slot));
      }
      this.slots = slots;
    });
  }

  /**
   * Has the config changed on the board since we last read it?
   *
   * One frame: READ_BEGIN returns a CRC-32 of the live config without sending
   * any of it. The CDC console can edit behind this app's back, so this is what
   * stops a write from silently discarding someone's `bind` at the terminal.
   */
  async deviceChanged(): Promise<boolean> {
    const client = this.#client;
    const local = this.deviceCopy;
    if (!client || !local) return false;
    const { crc } = await client.readBegin();
    return crc !== crc32(local);
  }

  /* --- Editing ------------------------------------------------------------ */

  /** Copy, patch, reassign -- see the note at the top of this file. */
  editCell(table: Table, mode: number, index: number, cell: Cell): void {
    const current = this.working;
    if (!current) return;
    const next = current.slice();
    setCell(next, table, mode, index, cell);
    this.working = next;
  }

  /** Throw away local edits and go back to what the board has. */
  revert(): void {
    this.working = this.deviceCopy?.slice() ?? null;
  }

  /* --- Plumbing ----------------------------------------------------------- */

  async #run(action: (client: DetentClient) => Promise<void>): Promise<void> {
    const client = this.#client;
    if (!client) return;
    this.busy = true;
    try {
      await action(client);
      this.error = null;
    } catch (error) {
      this.error = describe(error);
    } finally {
      this.busy = false;
    }
  }
}

function describe(error: unknown): string {
  return error instanceof Error ? error.message : String(error);
}

/** One session per page. Exported as a value because there is exactly one
 *  board being edited at a time, and threading it through every component
 *  would buy nothing. */
export const session = new Session();
