/**
 * The app's session: what is connected, what the board has, what we are editing.
 *
 * A `.svelte.ts` module, which is what lets runes be used outside a component.
 *
 * The two config buffers are `$state.raw` rather than `$state`, and that is
 * load-bearing. Plain `$state` deep-proxies what you give it so that mutating a
 * property triggers an update; that is the wrong model for a 3288-byte payload
 * held as raw bytes. Instead every edit copies, patches the copy and reassigns,
 * and the reassignment is what the UI reacts to. A copy costs microseconds, and
 * in exchange `deviceCopy` can never be quietly mutated into agreeing with
 * `working` -- which is the bug that would break drift detection.
 */

import {
  DetentClient,
  ProtoError,
  hasCap,
  type DeviceInfo,
  type SlotInfo,
} from "./proto/client";
import { BOARD_HAS_ENC_SW, CAP, FAULT_TEXT, STATUS } from "./proto/constants";
import { crc32 } from "./proto/crc32";
import { MockDevice } from "./proto/mock";
import { TransportError, type Transport } from "./proto/transport";
import { requestDevice } from "./proto/webhid";
import {
  locate,
  setCell,
  writeMacro,
  type Cell,
  type Location,
  type Step,
  type Table,
} from "./config/cells";
import { blankConfig } from "./config/blank";
import { validateConfig } from "./config/validate";

export type Connection = "disconnected" | "connecting" | "connected";

/**
 * What the editor is pointed at.
 *
 * "live" is the config the board is running -- RAM, changed by APPLY. A slot is
 * one of the flash profiles, which the board may or may not currently be
 * running, and which is read and written without disturbing it either way.
 */
export type Target = { kind: "live" } | { kind: "slot"; slot: number };

export function targetLabel(target: Target): string {
  return target.kind === "live" ? "the live config" : `slot ${target.slot}`;
}

export class Session {
  /** Where the connection is in its lifecycle. */
  status = $state<Connection>("disconnected");
  /** The last thing that went wrong, for the banner. Cleared on any success. */
  error = $state<string | null>(null);
  /** True while the user is waiting on something, so controls can disable
   *  themselves. Not "a frame is in flight": the 1 Hz poll runs quiet, because
   *  a control that disables once a second is at best a flicker and at worst --
   *  for a `<select>` -- a dropdown that closes as you reach for it. */
  busy = $state(false);

  /** `proto_info_t` from the last HELLO or STATUS. */
  info = $state<DeviceInfo | null>(null);
  slots = $state<SlotInfo[]>([]);

  /** Exactly what the board last gave us *for `target`*. Never edited. */
  deviceCopy = $state.raw<Uint8Array | null>(null);
  /** What the editor is changing. Written to the board only on demand. */
  working = $state.raw<Uint8Array | null>(null);

  /**
   * What the editor is pointed at: the live config, or a flash profile.
   *
   * Everything above this line is target-agnostic -- `working` is just bytes,
   * and Bindings, Macros and Backup all edit it without caring where it came
   * from. Only the two ends know: `#readTarget()` picks the read verb and
   * `writeToDevice()` picks the commit verb.
   */
  target = $state.raw<Target>({ kind: "live" });

  /**
   * The targeted slot holds nothing, so `deviceCopy` is a *seed* rather than a
   * copy of it -- an empty profile, from `blankConfig()`.
   *
   * Deliberately not a copy of the live config: a new profile that is silently
   * a duplicate of the running one is easy to write back without noticing, and
   * building a MIDI-only profile would start by deleting sixteen bindings.
   */
  targetEmpty = $state(false);

  /**
   * A slot write landed on the slot the board is running, so flash now holds
   * the edit and RAM still holds the copy the board loaded earlier.
   *
   * Reported, never resolved automatically: the fix is a LOAD, which runs the
   * firmware's `config_changed()` and so drops every held key and silences
   * every sounding note. That is the user's call to make.
   */
  staleActive = $state(false);

  /** Which binding layer the UI is showing. Independent of the board's own
   *  active mode -- looking at the MIDI layer must not switch the board into
   *  it. `info.activeMode` is what the board is actually doing. */
  viewMode = $state(0);

  /** True when this is a simulated device, so the UI can say so plainly rather
   *  than letting someone think they are editing hardware. */
  isMock = $state(false);

  /**
   * Whether the board on the other end actually has encoder shaft switches.
   *
   * The `sw` binding table exists in every config -- the bytes are part of the
   * format on every board, because deleting them would move every offset after
   * them -- so the config alone cannot answer this. `board_caps` from the
   * handshake can.
   *
   * Disconnected, this falls back to the board this bundle was generated
   * against, so editing a backup with nothing plugged in still draws the right
   * board rather than the most generous one.
   */
  get hasEncSw(): boolean {
    return this.info != null ? hasCap(this.info, CAP.ENC_SW) : BOARD_HAS_ENC_SW !== 0;
  }

  /**
   * The byte the device (or the local mirror) objected to, resolved back to the
   * thing the user was editing.
   *
   * This is what `config_fault_t` is for: the firmware reports an offset
   * precisely so a configurator can point at the cell rather than saying
   * "invalid" and leaving someone to hunt.
   */
  fault = $state<{ text: string; where: Location } | null>(null);

  /** Set when the board's config changed underneath us -- someone edited it
   *  from the CDC console, or a key bound to ACTION_SLOT loaded another
   *  profile. Cleared by re-reading or by overwriting anyway. */
  drift = $state(false);

  /** The slot the board switched to, when a poll caught that as the cause of
   *  `drift`. Null when drift was found by the pre-write CRC check, which knows
   *  only that the bytes moved and not who moved them. */
  driftSlot = $state<number | null>(null);

  #client: DetentClient | null = null;
  #transport: Transport | null = null;
  #poll: ReturnType<typeof setInterval> | null = null;

  /*
   * One request at a time, in the order they were asked for.
   *
   * `DetentClient` refuses a second request while one is in flight, which was
   * fine while every request came from a click. The STATUS poll is the first
   * caller that fires on its own schedule, so without a queue a poll landing a
   * millisecond before a user's write would fail the write with "a STATUS
   * request is still in flight". Chaining costs nothing when nothing overlaps.
   */
  #chain: Promise<unknown> = Promise.resolve();

  #serialize<T>(fn: () => Promise<T>): Promise<T> {
    /* Both arms, so one rejection does not strand the queue. */
    const next = this.#chain.then(fn, fn);
    this.#chain = next.catch(() => {});
    return next;
  }

  get client(): DetentClient | null {
    return this.#client;
  }

  /**
   * Unsaved edits: the working copy differs from what the target holds.
   *
   * Note what this means rather than what it looks like -- "the target does not
   * hold what is on screen", not "you typed something". An empty slot holds
   * nothing at all, so it is dirty from the moment it is targeted, and that is
   * exactly what lets the write button create it from a seed nobody edited.
   */
  dirty = $derived.by(() => {
    const { working, deviceCopy } = this;
    if (!working) return false;
    if (this.targetEmpty) return true;
    if (!deviceCopy) return false;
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

  /**
   * Open a simulated board. The whole app works against this, which is how it
   * stays developable with no hardware.
   *
   * Takes an optional device so a caller can keep a typed handle on it and
   * drive the parts a real board would decide for itself -- `inputIdle`,
   * `storageOk`, reply latency. That is what the tests do, and it beats casting
   * the `Transport` back to something it is not.
   */
  async connectMock(device: MockDevice = new MockDevice()): Promise<void> {
    await this.#open(async () => device, true);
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
      this.#startPolling();
    } catch (error) {
      await this.disconnect();
      this.error = describe(error);
    }
  }

  async disconnect(): Promise<void> {
    this.#stopPolling();
    await this.#transport?.close().catch(() => {});
    this.#transport = null;
    this.#client = null;
    this.info = null;
    this.slots = [];
    this.deviceCopy = null;
    this.working = null;
    this.target = { kind: "live" };
    this.targetEmpty = false;
    this.staleActive = false;
    this.isMock = false;
    this.status = "disconnected";
  }

  /* --- Reading ------------------------------------------------------------ */

  /** Re-read whatever the target holds, discarding local edits. */
  async reload(): Promise<void> {
    this.error = null;
    await this.#readTarget();
  }

  /**
   * Point the editor at something else and read it.
   *
   * Discards local edits by definition -- the caller is expected to have asked
   * first, which is the same contract `loadSlot()` documents and the same
   * confirmation `SlotManager` already puts in front of a load.
   */
  async setTarget(target: Target): Promise<void> {
    this.error = null;
    await this.#readTarget(target);
  }

  /**
   * Fill the buffers from the target.
   *
   * Deliberately separate from `reload()` in one respect: it does not clear
   * `error`. The auto-follow in `refreshStatus()` calls this from a background
   * poll, and a poll must not wipe a banner nobody has read yet.
   *
   * An empty slot is discovered by *asking* rather than by trusting
   * `slots[n].valid`, which is a cache. One refusal frame costs nothing, and
   * the device staying the authority is the house rule.
   */
  async #readTarget(target: Target = this.target, quiet = false): Promise<void> {
    await this.#run(async (client) => {
      let config: Uint8Array;
      let empty = false;
      if (target.kind === "live") {
        config = await client.readConfig();
      } else {
        try {
          config = await client.readConfig(target.slot);
        } catch (error) {
          if (!(error instanceof ProtoError && error.status === STATUS.ERR_SLOT_EMPTY)) {
            throw error;
          }
          // Nothing saved there yet, so start from an empty profile. No round
          // trip: the board has nothing to tell us about a slot that is blank.
          config = blankConfig();
          empty = true;
        }
      }
      /* The target moves only once the bytes are in hand. A read can fail --
       * an unplugged board, or firmware older than SLOT_READ_BEGIN, which
       * answers ERR_CMD -- and a target that moved without its config would
       * label the previous one's bytes as this one's. */
      this.target = target;
      this.deviceCopy = config;
      this.working = config.slice();
      this.targetEmpty = empty;
      this.drift = false;
      this.driftSlot = null;
      this.staleActive = false;
      this.fault = null;
    }, quiet);
  }

  /**
   * Ask the board what it is doing, and notice if it has moved underneath us.
   *
   * `activeSlot` changing means a key bound to ACTION_SLOT loaded a different
   * profile, so the config on the board is now a different config and the
   * working copy is against a profile that is no longer loaded. That is exactly
   * what `drift` says, and naming the slot lets the banner say what happened
   * rather than guessing at a console edit.
   */
  async refreshStatus(quiet = false): Promise<void> {
    let moved = false;
    await this.#run(async (client) => {
      const was = this.info?.activeSlot;
      this.info = await client.status();
      moved = was !== undefined && this.info.activeSlot !== was;
    }, quiet);
    if (!moved || !this.info) return;

    /* Each of these is its own queued request, never nested: `#serialize`
     * chains on a promise this call is already part of, so a `#run` inside a
     * `#run` would wait on itself forever. */
    await this.refreshSlots(quiet);

    if (this.target.kind === "slot") {
      /* Not drift. The profile on screen is not the one running -- that is the
       * point -- and its bytes did not move. The only thing the board
       * switching can settle here is whether it has caught up to a write. */
      if (this.info.activeSlot === this.target.slot) this.staleActive = false;
      return;
    }

    if (this.dirty) {
      /* There is something to lose, so say so rather than discarding it. */
      this.drift = true;
      this.driftSlot = this.info.activeSlot;
      return;
    }

    /* Nothing to lose, so follow it. A banner whose only sensible answer is
     * "re-read" is a worse version of re-reading. */
    await this.#readTarget(this.target, quiet);
  }

  /*
   * The board can move underneath this app without being asked to: the CDC
   * console can edit it, and a key bound to ACTION_SLOT can swap the whole
   * profile. The protocol is strictly request/response and never pushes, so
   * noticing means asking.
   *
   * STATUS is one frame and is explicitly safe mid-transfer, but it is skipped
   * while another request is in flight so a poll can never sit in front of a
   * user's write. `activeSlot` moving is the interesting edge: the config on
   * the board is now a different config, so any local edit is against a
   * profile that is no longer loaded -- which is exactly what `drift` says.
   */
  #startPolling(): void {
    this.#stopPolling();
    this.#poll = setInterval(() => void this.#pollOnce(), 1000);
  }

  #stopPolling(): void {
    if (this.#poll !== null) {
      clearInterval(this.#poll);
      this.#poll = null;
    }
  }

  async #pollOnce(): Promise<void> {
    /* Skipped rather than queued while the user is doing something: a poll is
     * never worth adding latency to a click, and the next tick is a second
     * away. `error` is restored because a poll must not clear a banner the user
     * has not read, nor raise one of its own -- the next real request will
     * surface a connection that has genuinely gone. */
    if (!this.#client || this.busy) return;
    const banner = this.error;
    /* The whole "the slot moved" policy lives in refreshStatus(), including
     * the slot-list refresh. Comparing activeSlot here as well is how you get
     * half of it to fire. */
    await this.refreshStatus(true);
    this.error = banner;
  }

  async refreshSlots(quiet = false): Promise<void> {
    await this.#run(async (client) => {
      const count = this.info?.slotCount ?? 0;
      const slots: SlotInfo[] = [];
      for (let slot = 0; slot < count; slot++) {
        slots.push(await client.slotInfo(slot));
      }
      this.slots = slots;
    }, quiet);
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
    const target = this.target;
    try {
      const { crc } =
        target.kind === "live" ? await client.readBegin() : await client.readBegin(target.slot);
      /* The slot was empty when we read it and answers now, so someone filled
       * it in behind us. Same kind of news, same banner. */
      return this.targetEmpty || crc !== crc32(local);
    } catch (error) {
      /* And the mirror of that: the slot we were editing was erased. Only news
       * if it held something when we started. */
      if (error instanceof ProtoError && error.status === STATUS.ERR_SLOT_EMPTY) {
        return !this.targetEmpty;
      }
      throw error;
    }
  }

  /* --- Editing ------------------------------------------------------------ */

  /** Copy, patch, reassign -- see the note at the top of this file. */
  editCell(table: Table, mode: number, index: number, cell: Cell): void {
    const current = this.working;
    if (!current) return;
    const next = current.slice();
    setCell(next, table, mode, index, cell);
    this.working = next;
    this.fault = null;
  }

  /**
   * Replace a macro slot. Same copy-patch-reassign as `editCell`.
   *
   * Whole-slot rather than per-step because inserting or deleting a step moves
   * every step after it, and `writeMacro` also clears the tail -- which the
   * firmware checks.
   */
  editMacro(slot: number, steps: readonly Step[]): void {
    const current = this.working;
    if (!current) return;
    const next = current.slice();
    writeMacro(next, slot, steps);
    this.working = next;
    this.fault = null;
  }

  /** Throw away local edits and go back to what the target holds -- or, for a
   *  slot that holds nothing yet, back to the seed it started from. */
  revert(): void {
    this.working = this.deviceCopy?.slice() ?? null;
    this.fault = null;
  }

  /** What the local mirror of `config_validate()` makes of the working copy.
   *  The device is still the authority; this is so the write button can be
   *  disabled rather than failing. */
  localFault = $derived.by(() => {
    const working = this.working;
    return working ? validateConfig(working) : null;
  });

  /* --- Writing ------------------------------------------------------------ */

  /**
   * Send the working copy to the board and commit it. RAM only -- it is lost on
   * power-cycle until saved to a slot.
   *
   * Deliberately explicit rather than applying on every keystroke. There is no
   * partial-write verb, so one cell costs a full read, write and apply; and
   * every APPLY runs the firmware's `config_changed()`, which drops every
   * latched binding, stops the macro player and releases sounding notes. Doing
   * that thirty times while someone drags a slider would be audible.
   *
   * @param force overwrite even if the board changed underneath us.
   */
  async writeToDevice(force = false): Promise<boolean> {
    const client = this.#client;
    const working = this.working;
    if (!client || !working) return false;

    this.busy = true;
    this.error = null;
    try {
      // Always check for drift immediately before writing. One frame, and it is
      // what stops this from silently discarding a `bind` typed at the console.
      if (!force && (await this.deviceChanged())) {
        this.drift = true;
        this.error = null;
        return false;
      }

      await client.writeConfig(working);

      const target = this.target;
      if (target.kind === "live") {
        await client.apply();
      } else {
        // Not save(): that persists what the board is *running* and re-homes
        // the active slot onto what it wrote. The board carrying on untouched
        // is the entire point.
        await client.slotWrite(target.slot);
      }

      this.deviceCopy = working.slice();
      this.targetEmpty = false;
      this.drift = false;
      this.driftSlot = null;
      this.fault = null;
      this.error = null;
      // active_slot and active_mode can both have moved.
      this.info = await client.status();
      // Flash holds these bytes now; RAM still holds the copy the board loaded
      // earlier. Saying so is all this does -- see `staleActive`.
      this.staleActive = target.kind === "slot" && this.info.activeSlot === target.slot;
      return true;
    } catch (error) {
      this.#reportWriteFailure(error);
      return false;
    } finally {
      this.busy = false;
      // `valid` and `seq` moved for a slot write, and a failed one may still
      // have moved them -- refresh either way, as the slot verbs do.
      if (this.target.kind === "slot") await this.refreshSlots();
    }
  }

  /** Persist the live config to a flash slot. */
  async saveToSlot(slot: number): Promise<boolean> {
    const client = this.#client;
    if (!client) return false;
    this.busy = true;
    this.error = null;
    try {
      await client.save(slot);
      this.info = await client.status();
      return true;
    } catch (error) {
      this.#reportWriteFailure(error);
      return false;
    } finally {
      this.busy = false;
      await this.refreshSlots();
      /* This app just overwrote the bytes the editor is pointed at, with a
       * config it is not showing. Same event as a console edit, so the same
       * rule: re-read when there is nothing to lose, say so when there is. */
      if (this.target.kind === "slot" && this.target.slot === slot) {
        if (this.dirty) this.drift = true;
        else await this.#readTarget();
      }
    }
  }

  /**
   * Load a slot over the live config.
   *
   * Discards local edits by definition -- the caller is expected to have asked
   * first. Like APPLY, this runs the firmware's `config_changed()`, so it
   * refuses while an input is held.
   */
  async loadSlot(slot: number): Promise<boolean> {
    return this.#slotVerb((client) => client.load(slot), { live: true, slot });
  }

  /** Load a slot and make it the one that boots. Flash write. */
  async useSlot(slot: number): Promise<boolean> {
    return this.#slotVerb((client) => client.use(slot), { live: true, slot });
  }

  /** Erase a slot back to how a fresh device looks. Flash write. */
  async eraseSlot(slot: number): Promise<boolean> {
    return this.#slotVerb((client) => client.erase(slot), { live: false, slot });
  }

  /** Label a slot. Cosmetic -- the name lives in the directory sector, not in
   *  the config. Flash write. */
  async renameSlot(slot: number, label: string): Promise<boolean> {
    return this.#slotVerb((client) => client.name(slot, label), { live: false });
  }

  /**
   * @param moves what the verb changed: the live config, one slot's bytes, or
   *   only directory metadata.
   *
   *   This used to be "does the working copy need re-reading", which was the
   *   same question only while the editor could point at nothing but the live
   *   config. Now the working copy is re-read when the thing that moved is the
   *   thing on screen and left alone when it is not -- under a slot target a
   *   LOAD changes what the board is running and nothing about the profile
   *   being edited, and an ERASE of that profile destroys it while the live
   *   config is untouched.
   */
  async #slotVerb(
    verb: (client: DetentClient) => Promise<void>,
    moves: { live: boolean; slot?: number } = { live: true },
  ): Promise<boolean> {
    const client = this.#client;
    if (!client) return false;
    const target = this.target;
    this.busy = true;
    this.error = null;
    try {
      await verb(client);
      this.info = await client.status();

      if (target.kind === "live" && moves.live) {
        const config = await client.readConfig();
        this.deviceCopy = config;
        this.working = config.slice();
        this.drift = false;
        this.driftSlot = null;
        this.fault = null;
      } else if (target.kind === "slot" && moves.slot === target.slot) {
        if (moves.live) {
          /* LOAD or USE of the profile on screen: its bytes did not move, so
           * the editor keeps them. All that changed is that the board has now
           * caught up to whatever was written. */
          this.staleActive = false;
        } else {
          /* ERASE of the profile on screen. Keep the edits and mark it empty:
           * the next write recreates the slot, and Discard still goes back to
           * what it used to hold. */
          this.targetEmpty = true;
        }
      }
      return true;
    } catch (error) {
      this.#reportWriteFailure(error);
      return false;
    } finally {
      this.busy = false;
      await this.refreshSlots();
    }
  }

  /** Reload the compiled defaults into the live config. RAM only, so a power
   *  cycle brings the saved config back. */
  async restoreDefaults(): Promise<boolean> {
    return this.#slotVerb((client) => client.defaults());
  }

  #reportWriteFailure(error: unknown): void {
    this.fault = null;

    if (error instanceof ProtoError) {
      if (error.status === STATUS.ERR_INVALID && error.fault) {
        const where = locate(error.fault.offset);
        const what = FAULT_TEXT[error.fault.code] ?? "an unknown problem";
        this.fault = { text: what, where };
        this.error = `The board refused this config: ${what} at ${where.label}.`;
        return;
      }
      if (error.status === STATUS.ERR_BUSY) {
        // Not a failure so much as bad timing, and the fix is obvious once
        // said out loud.
        this.error =
          "The board is busy — a key is held, a shaft switch is down, or a macro " +
          "is playing. Let go and try again.";
        return;
      }
      if (error.status === STATUS.ERR_STORAGE) {
        this.error =
          "The board cannot write to flash: the firmware image has grown into the " +
          "config region, so every slot verb refuses.";
        return;
      }
      if (error.status === STATUS.ERR_SLOT_EMPTY) {
        this.error =
          "That slot holds nothing this firmware can use. Save a config into it " +
          "first — pointing the boot slot at an empty one would quietly demote " +
          "the board to its compiled defaults on the next power cycle.";
        return;
      }
    }
    this.error = describe(error);
  }

  /* --- Plumbing ----------------------------------------------------------- */

  /**
   * Run one request, turning a throw into `error`.
   *
   * Deliberately does NOT clear `error` on success. Background refreshes go
   * through here too, and `saveToSlot` refreshes the slot list in its `finally`
   * -- so clearing on success meant a storage failure was reported and then
   * immediately wiped by the refresh that followed it. Errors are cleared where
   * a user action starts instead, which is the only place that knows the
   * previous failure is no longer being looked at.
   */
  async #run(
    action: (client: DetentClient) => Promise<void>,
    quiet = false,
  ): Promise<void> {
    const client = this.#client;
    if (!client) return;
    /* `busy` means "the user is waiting on something", not "a frame is in
     * flight". The 1 Hz status poll is a frame in flight once a second and the
     * user is never waiting on it, so it runs quiet -- otherwise every control
     * that disables on `busy` flickers at 1 Hz, and the one control where that
     * is fatal rather than ugly is the target `<select>`: disabling a `<select>`
     * closes its open dropdown, so the list vanishes as you reach for it. */
    if (!quiet) this.busy = true;
    try {
      await this.#serialize(() => action(client));
    } catch (error) {
      this.error = describe(error);
    } finally {
      if (!quiet) this.busy = false;
    }
  }
}

function describe(error: unknown): string {
  if (error instanceof ProtoError && error.status === STATUS.ERR_CMD) {
    /* The board did not recognise the verb. Since appending a command costs no
     * PROTO_VERSION bump, the handshake cannot catch this -- an older board
     * agrees about versions and sizes and then refuses the verb itself. */
    return (
      "This board's firmware does not have that command. Reflash it from this " +
      "checkout — the handshake cannot tell you, because appending a command " +
      "does not change the protocol version."
    );
  }
  return error instanceof Error ? error.message : String(error);
}

/** One session per page. Exported as a value because there is exactly one
 *  board being edited at a time, and threading it through every component
 *  would buy nothing. */
export const session = new Session();
