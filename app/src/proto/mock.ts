/**
 * A detent, in TypeScript.
 *
 * This implements `Transport`, so `DetentClient` cannot tell it from a board:
 * the shared staging buffer, all four `proto_state` values, the BEGIN-seizes
 * rule, and every refusal `proto.c` can produce, in the order it produces them.
 *
 * It is worth as much as the app. The whole UI becomes developable and testable
 * with no hardware attached, and the mock doubles as executable documentation
 * of the wire contract -- `client.contract.test.ts` runs the client against it
 * through the same assertions `detent_proto.py selftest` makes against real
 * firmware, which is what says the client is right and this is faithful.
 *
 * Where the ordering of checks looks fussy, it is deliberate: `do_apply()`
 * tests staged-ness before busy before CRC before validity, and `gate_flash()`
 * tests storage before busy. A host that relies on which refusal it gets would
 * otherwise pass here and fail on hardware.
 */

import {
  ACTION,
  BOARD,
  BOARD_NAME,
  CHUNKS,
  CMD,
  CONFIG_MAGIC,
  CONFIG_SIZE,
  CONFIG_VERSION,
  DATA_SIZE,
  ENC_COUNT,
  FRAME_SIZE,
  INFO_OFF,
  INFO_SIZE,
  MACRO_OP,
  MACRO_SLOTS,
  MACRO_STEPS,
  MODE_COUNT,
  MODE_CYCLE,
  OFF,
  PROTO_VERSION,
  SLOT_NONE,
  SLOT_OFF,
  STATE,
  STATUS,
  STORAGE_NAME_LEN,
  STORAGE_SLOTS,
  CONFIG_KEYS,
} from "./constants";
import { crc32 } from "./crc32";
import { decodeFrame, type Frame } from "./frame";
import type { Transport } from "./transport";
import { setCell, setSettings, setStep, type Cell } from "../config/cells";
import { validateConfig } from "../config/validate";

/* --- A plausible starting config ------------------------------------------- */

/**
 * A valid config for the mock to boot with.
 *
 * This is a *stand-in*, not a copy of `firmware/src/config.c`'s table. It is
 * shaped like the defaults the README describes -- hex digits and a macro in
 * mode 0, a chromatic run and two CCs in mode 1 -- so the UI has something
 * recognisable to render, but a real board's DEFAULTS verb returns the
 * firmware's own table and the two are not asserted to match. Nothing should
 * ever test one against the other.
 */
export function mockDefaultConfig(): Uint8Array {
  const config = new Uint8Array(CONFIG_SIZE);
  const view = new DataView(config.buffer);

  view.setUint32(OFF.OFF_MAGIC, CONFIG_MAGIC, true);
  view.setUint16(OFF.OFF_VERSION, CONFIG_VERSION, true);
  view.setUint16(OFF.OFF_SIZE, CONFIG_SIZE, true);

  const cell = (type: number, arg8 = 0, arg16 = 0): Cell => ({ type, arg8, arg16 });

  // HID keycodes for the hex digits: '0' is 0x27, '1'..'9' run from 0x1E,
  // 'a'..'f' from 0x04.
  const hexDigitKeycode = (n: number): number =>
    n === 0 ? 0x27 : n < 10 ? 0x1e + (n - 1) : 0x04 + (n - 10);

  // The last key cycles the mode, in both layers -- otherwise MIDI mode has no
  // way back on a board with no shaft switches (CAP.ENC_SW), which is what the
  // firmware's own table does and why. The macro is left unbound as a result.
  for (let i = 0; i < CONFIG_KEYS; i++) {
    if (i < CONFIG_KEYS - 1) {
      setCell(config, "key", 0, i, cell(ACTION.KEY, 0, hexDigitKeycode(i)));
      setCell(config, "key", 1, i, cell(ACTION.MIDI_NOTE, 0, 48 + i)); // chromatic from C3
    } else {
      for (let mode = 0; mode < MODE_COUNT; mode++) {
        setCell(config, "key", mode, i, cell(ACTION.MODE, MODE_CYCLE));
      }
    }
  }

  // Consumer usages: volume up/down, next/previous track.
  setCell(config, "cw", 0, 0, cell(ACTION.CONSUMER, 0, 0xe9));
  setCell(config, "ccw", 0, 0, cell(ACTION.CONSUMER, 0, 0xea));
  setCell(config, "cw", 0, 1, cell(ACTION.CONSUMER, 0, 0xb5));
  setCell(config, "ccw", 0, 1, cell(ACTION.CONSUMER, 0, 0xb6));

  // Encoders as CC in MIDI mode.
  setCell(config, "cw", 1, 0, cell(ACTION.MIDI_CC, 16, 2));
  setCell(config, "ccw", 1, 0, cell(ACTION.MIDI_CC, 16, 2));
  setCell(config, "cw", 1, 1, cell(ACTION.MIDI_CC, 17, 2));
  setCell(config, "ccw", 1, 1, cell(ACTION.MIDI_CC, 17, 2));

  // The `sw` table stays entirely unbound: it is real config bytes on every
  // board (removing it would move every offset after it) and hardware on none
  // of them yet. `caps` on the mock device is what says so.

  // Macro 0 types "detent", then waits a random 200-600 ms and types "!" --
  // the wait is there so the editor has a random range to show with no board
  // attached, and so the contract test moves a non-zero arg16b over the wire.
  const typed = [0x07, 0x08, 0x17, 0x08, 0x11, 0x17];
  for (const [step, keycode] of typed.entries()) {
    setStep(config, 0, step, cell(MACRO_OP.TAP, 0, keycode));
  }
  setStep(config, 0, typed.length, { type: MACRO_OP.DELAY, arg8: 0, arg16: 200, arg16b: 600 });
  setStep(config, 0, typed.length + 1, cell(MACRO_OP.TAP, 0x02, 0x1e));

  setSettings(config, {
    defaultMode: 0,
    midiChannel: 0,
    midiVelocity: 100,
    midiCcRelative: 0,
  });

  return config;
}

/* --- The device ------------------------------------------------------------ */

interface MockSlot {
  payload: Uint8Array | null;
  name: string;
  /** Writes since the slot was last fresh. Diagnostics only, but the UI shows
   *  it, so the mock keeps it honest. */
  seq: number;
}

export interface MockOptions {
  /** Board ID, so a test can tell two mocks apart. Eight bytes, hex. */
  boardId?: string;
  /** How long a reply takes. 0 keeps tests fast; raise it to see the UI's
   *  pending states, or above the client's timeouts to exercise those. */
  latencyMs?: number;
  config?: Uint8Array;
}

export class MockDevice implements Transport {
  readonly label = "detent (mock)";

  /** Settable by tests and by a UI demo mode: false makes APPLY and every flash
   *  verb refuse with ERR_BUSY, the way a held key does. */
  inputIdle = true;
  /** False makes every flash verb refuse with ERR_STORAGE, the way a firmware
   *  image grown into the config region does. */
  storageOk = true;

  /** Which board this pretends to be, and what is populated on it. Settable so
   *  a test can drive the UI against a board with shaft switches -- rev A has
   *  none, and the `sw` bindings exist in its config regardless. */
  boardModel: number = BOARD.DETENT_REV_A;
  boardCaps = 0;
  boardName = BOARD_NAME;

  /** Every request this device has been sent, for tests that assert on traffic
   *  rather than on results. */
  readonly log: Frame[] = [];

  #receive: ((frame: Uint8Array) => void) | null = null;
  #closed = false;
  #latencyMs: number;
  #boardId: Uint8Array;

  #config: Uint8Array;
  #defaults: Uint8Array;
  #activeSlot = SLOT_NONE;
  #activeMode = 0;
  #bootSlot = 0;
  #slots: MockSlot[];

  // The single staging buffer both directions share, and its state machine.
  #stage = new Uint8Array(CONFIG_SIZE);
  #stageLen = 0;
  #stageCrc = 0;
  #cursor = 0;
  #state: number = STATE.IDLE;

  #rxDropped = 0;

  constructor(options: MockOptions = {}) {
    this.#latencyMs = options.latencyMs ?? 0;
    this.#defaults = options.config ? options.config.slice() : mockDefaultConfig();
    this.#config = this.#defaults.slice();
    this.#boardId = new Uint8Array(8);
    const id = options.boardId ?? "e66038b713878e29";
    for (let i = 0; i < 8; i++) {
      this.#boardId[i] = parseInt(id.slice(i * 2, i * 2 + 2), 16) || 0;
    }
    this.#slots = Array.from({ length: STORAGE_SLOTS }, () => ({
      payload: null,
      name: "",
      seq: 0,
    }));
  }

  /* --- Inspection, for tests --------------------------------------------- */

  /** The live config. A copy: nothing outside should be able to edit the
   *  device's state without going through a verb. */
  get config(): Uint8Array {
    return this.#config.slice();
  }

  get state(): number {
    return this.#state;
  }

  /** Reply delay. Settable mid-test so a timeout can be provoked and then
   *  recovered from. */
  get latency(): number {
    return this.#latencyMs;
  }

  set latency(ms: number) {
    this.#latencyMs = ms;
  }

  get activeSlot(): number {
    return this.#activeSlot;
  }

  slotPayload(slot: number): Uint8Array | null {
    return this.#slots[slot]?.payload?.slice() ?? null;
  }

  /* --- Transport --------------------------------------------------------- */

  setReceiver(receive: (frame: Uint8Array) => void): void {
    this.#receive = receive;
  }

  async send(bytes: Uint8Array): Promise<void> {
    if (this.#closed) {
      throw new Error("mock device is closed");
    }
    const request = decodeFrame(bytes);
    this.log.push(request);

    const reply = this.#handle(request);

    // Answer asynchronously, always. A synchronous reply would let a caller
    // accidentally depend on ordering that a real USB round trip cannot give
    // it, and the bug would only appear against hardware.
    const deliver = () => this.#receive?.(reply);
    if (this.#latencyMs > 0) {
      setTimeout(deliver, this.#latencyMs);
    } else {
      queueMicrotask(deliver);
    }
  }

  async close(): Promise<void> {
    this.#closed = true;
    this.#receive = null;
  }

  /* --- Replies ------------------------------------------------------------ */

  #reply(request: Frame, status: number, arg = 0, data?: Uint8Array): Uint8Array {
    const bytes = new Uint8Array(FRAME_SIZE);
    const view = new DataView(bytes.buffer);
    view.setUint8(0, request.cmd);
    view.setUint8(1, request.seq);
    view.setUint8(2, status);
    view.setUint8(3, 0);
    view.setUint16(4, arg, true);
    view.setUint16(6, data?.length ?? 0, true);
    if (data) bytes.set(data, 8);
    return bytes;
  }

  #abortTransfer(): void {
    this.#state = STATE.IDLE;
    this.#stageLen = 0;
    this.#cursor = 0;
  }

  /** `arg_slot()`: range-check the slot argument. */
  #argSlot(request: Frame): number | null {
    return request.arg >= STORAGE_SLOTS ? null : request.arg;
  }

  /** `gate_flash()`: storage first, then busy. The order is part of the
   *  contract -- a board with no usable region says ERR_STORAGE even while a
   *  key is held. */
  #gateFlash(): number | null {
    if (!this.storageOk) return STATUS.ERR_STORAGE;
    if (!this.inputIdle) return STATUS.ERR_BUSY;
    return null;
  }

  #handle(request: Frame): Uint8Array {
    // Reserved header bits are refused rather than ignored, before anything
    // looks at the command.
    if (request.flags !== 0) {
      return this.#reply(request, STATUS.ERR_FLAGS);
    }

    switch (request.cmd) {
      case CMD.HELLO:
        // Unconditional reset: the host's resync primitive can never be the
        // thing that fails.
        this.#abortTransfer();
        return this.#reply(request, STATUS.OK, 0, this.#info());

      case CMD.STATUS:
        return this.#reply(request, STATUS.OK, 0, this.#info());

      case CMD.SLOT_READ_BEGIN:
        return this.#slotReadBegin(request);

      case CMD.SLOT_WRITE:
        return this.#slotWrite(request);

      case CMD.ABORT:
        this.#abortTransfer();
        return this.#reply(request, STATUS.OK);

      case CMD.SLOT_INFO:
        return this.#slotInfo(request);

      case CMD.READ_BEGIN:
        return this.#readBegin(request);

      case CMD.READ_CHUNK:
        return this.#readChunk(request);

      case CMD.WRITE_BEGIN:
        return this.#writeBegin(request);

      case CMD.WRITE_CHUNK:
        return this.#writeChunk(request);

      case CMD.APPLY:
        return this.#apply(request);

      case CMD.DEFAULTS: {
        if (!this.inputIdle) return this.#reply(request, STATUS.ERR_BUSY);
        this.#abortTransfer();
        this.#config = this.#defaults.slice();
        this.#activeSlot = SLOT_NONE;
        return this.#reply(request, STATUS.OK);
      }

      case CMD.LOAD: {
        const slot = this.#argSlot(request);
        if (slot === null) return this.#reply(request, STATUS.ERR_ARG);
        if (!this.inputIdle) return this.#reply(request, STATUS.ERR_BUSY);
        this.#abortTransfer();
        const payload = this.#slots[slot]!.payload;
        if (!payload) return this.#reply(request, STATUS.ERR_SLOT_EMPTY);
        this.#config = payload.slice();
        this.#activeSlot = slot;
        return this.#reply(request, STATUS.OK);
      }

      case CMD.SAVE: {
        const slot = this.#argSlot(request);
        if (slot === null) return this.#reply(request, STATUS.ERR_ARG);
        const gate = this.#gateFlash();
        if (gate !== null) return this.#reply(request, gate);
        const entry = this.#slots[slot]!;
        entry.payload = this.#config.slice();
        entry.seq += 1;
        this.#activeSlot = slot;
        return this.#reply(request, STATUS.OK);
      }

      case CMD.USE: {
        const slot = this.#argSlot(request);
        if (slot === null) return this.#reply(request, STATUS.ERR_ARG);
        const gate = this.#gateFlash();
        if (gate !== null) return this.#reply(request, gate);
        this.#abortTransfer();
        const payload = this.#slots[slot]!.payload;
        // config_use() refuses to point the boot slot at nothing, which would
        // silently demote the board to compiled defaults on the next power up.
        if (!payload) return this.#reply(request, STATUS.ERR_SLOT_EMPTY);
        this.#config = payload.slice();
        this.#activeSlot = slot;
        this.#bootSlot = slot;
        return this.#reply(request, STATUS.OK);
      }

      case CMD.ERASE: {
        const slot = this.#argSlot(request);
        if (slot === null) return this.#reply(request, STATUS.ERR_ARG);
        const gate = this.#gateFlash();
        if (gate !== null) return this.#reply(request, gate);
        const entry = this.#slots[slot]!;
        entry.payload = null;
        entry.seq = 0;
        if (this.#activeSlot === slot) this.#activeSlot = SLOT_NONE;
        return this.#reply(request, STATUS.OK);
      }

      case CMD.NAME: {
        const slot = this.#argSlot(request);
        if (slot === null) return this.#reply(request, STATUS.ERR_ARG);
        const gate = this.#gateFlash();
        if (gate !== null) return this.#reply(request, gate);
        const raw = request.data.subarray(0, Math.min(request.len, STORAGE_NAME_LEN));
        const end = raw.indexOf(0);
        this.#slots[slot]!.name = new TextDecoder().decode(
          end === -1 ? raw : raw.subarray(0, end),
        );
        return this.#reply(request, STATUS.OK);
      }

      default:
        return this.#reply(request, STATUS.ERR_CMD);
    }
  }

  /* --- Transfers ---------------------------------------------------------- */

  /** `stage_for_read()`: stage `bytes` and answer with the size and CRC.
   *  Shared by both read verbs so the only thing that differs between reading
   *  the live config and reading a slot is where the bytes came from. */
  #stageForRead(request: Frame, bytes: Uint8Array): Uint8Array {
    // A BEGIN verb always seizes the buffer, abandoning whatever was in it.
    this.#stage.set(bytes);
    this.#stageLen = CONFIG_SIZE;
    this.#stageCrc = crc32(this.#stage);
    this.#cursor = 0;
    this.#state = STATE.READING;

    const crc = new Uint8Array(4);
    new DataView(crc.buffer).setUint32(0, this.#stageCrc, true);
    return this.#reply(request, STATUS.OK, this.#stageLen, crc);
  }

  #readBegin(request: Frame): Uint8Array {
    return this.#stageForRead(request, this.#config);
  }

  /**
   * `do_slot_read_begin()`: stage a stored slot without loading it.
   *
   * Both refusals come *before* the buffer is seized. A read that changes
   * nothing on the device must not be able to destroy a transfer in progress --
   * LOAD aborts before its peek, but LOAD moves the live config and this does
   * not. Nothing here touches `#config` or `#activeSlot`, which is the whole
   * point of the verb.
   */
  #slotReadBegin(request: Frame): Uint8Array {
    const slot = this.#argSlot(request);
    if (slot === null) return this.#reply(request, STATUS.ERR_ARG);
    const payload = this.#slots[slot]!.payload;
    if (!payload) return this.#reply(request, STATUS.ERR_SLOT_EMPTY);
    return this.#stageForRead(request, payload);
  }

  #readChunk(request: Frame): Uint8Array {
    if (this.#state !== STATE.READING) return this.#reply(request, STATUS.ERR_SEQUENCE);
    if (request.arg >= CHUNKS) return this.#reply(request, STATUS.ERR_ARG);

    const offset = request.arg * DATA_SIZE;
    const n = Math.min(this.#stageLen - offset, DATA_SIZE);
    return this.#reply(
      request,
      STATUS.OK,
      request.arg,
      this.#stage.subarray(offset, offset + n),
    );
  }

  #writeBegin(request: Frame): Uint8Array {
    if (request.arg !== CONFIG_SIZE) return this.#reply(request, STATUS.ERR_SIZE);
    if (request.len < 4) return this.#reply(request, STATUS.ERR_ARG);

    this.#stageCrc = new DataView(
      request.data.buffer,
      request.data.byteOffset,
      request.data.byteLength,
    ).getUint32(0, true);
    this.#stageLen = request.arg;
    this.#cursor = 0;
    this.#state = STATE.WRITING;
    return this.#reply(request, STATUS.OK);
  }

  #writeChunk(request: Frame): Uint8Array {
    if (this.#state !== STATE.WRITING) return this.#reply(request, STATUS.ERR_SEQUENCE);
    // Strictly sequential, so the staging buffer can never end up with holes
    // that the CRC would then have to be trusted to notice.
    if (request.arg !== Math.floor(this.#cursor / DATA_SIZE)) {
      return this.#reply(request, STATUS.ERR_SEQUENCE);
    }

    const want = Math.min(this.#stageLen - this.#cursor, DATA_SIZE);
    if (request.len !== want) return this.#reply(request, STATUS.ERR_ARG);

    this.#stage.set(request.data.subarray(0, want), this.#cursor);
    this.#cursor += want;
    if (this.#cursor === this.#stageLen) this.#state = STATE.STAGED;

    return this.#reply(request, STATUS.OK, request.arg);
  }

  #apply(request: Frame): Uint8Array {
    if (this.#state !== STATE.STAGED) return this.#reply(request, STATUS.ERR_SEQUENCE);
    if (!this.inputIdle) return this.#reply(request, STATUS.ERR_BUSY);

    const staged = this.#stage.subarray(0, this.#stageLen);
    if (crc32(staged) !== this.#stageCrc) {
      this.#abortTransfer();
      return this.#reply(request, STATUS.ERR_CRC);
    }

    const fault = validateConfig(staged);
    if (fault) {
      this.#abortTransfer();
      const payload = new Uint8Array(4);
      const view = new DataView(payload.buffer);
      view.setUint16(0, fault.code, true);
      view.setUint16(2, fault.offset, true);
      return this.#reply(request, STATUS.ERR_INVALID, 0, payload);
    }

    this.#config = staged.slice();
    this.#abortTransfer();
    return this.#reply(request, STATUS.OK);
  }

  /**
   * `do_slot_write()`: commit the staged config into a slot's flash.
   *
   * A sibling of `#apply` rather than something layered on it, mirroring the
   * firmware: same staged-ness check, same CRC, same validation reporting the
   * same `config_fault_t`, so nothing can reach flash that APPLY would have
   * refused. Only the last step differs.
   *
   * The refusal order is the contract and hosts pin it: slot first (as every
   * other slot verb does), then staged-ness, then the flash gates.
   */
  #slotWrite(request: Frame): Uint8Array {
    const slot = this.#argSlot(request);
    if (slot === null) return this.#reply(request, STATUS.ERR_ARG);
    if (this.#state !== STATE.STAGED) return this.#reply(request, STATUS.ERR_SEQUENCE);
    const gate = this.#gateFlash();
    if (gate !== null) return this.#reply(request, gate);

    const staged = this.#stage.subarray(0, this.#stageLen);
    if (crc32(staged) !== this.#stageCrc) {
      this.#abortTransfer();
      return this.#reply(request, STATUS.ERR_CRC);
    }

    const fault = validateConfig(staged);
    if (fault) {
      this.#abortTransfer();
      const payload = new Uint8Array(4);
      const view = new DataView(payload.buffer);
      view.setUint16(0, fault.code, true);
      view.setUint16(2, fault.offset, true);
      return this.#reply(request, STATUS.ERR_INVALID, 0, payload);
    }

    const entry = this.#slots[slot]!;
    // .slice(), never the #stage view: aliasing it would let a later
    // WRITE_CHUNK rewrite what is supposed to be in flash.
    entry.payload = staged.slice();
    entry.seq += 1;
    // Deliberately not `#activeSlot = slot` and deliberately not touching
    // #config. That is the entire difference from SAVE -- storage_write_slot()
    // does not move the active slot, so the board goes on running whatever it
    // loaded, including when this is the slot it loaded.
    this.#abortTransfer();
    return this.#reply(request, STATUS.OK);
  }

  /* --- Payloads ----------------------------------------------------------- */

  #info(): Uint8Array {
    const data = new Uint8Array(INFO_SIZE);
    const view = new DataView(data.buffer);
    view.setUint16(INFO_OFF.proto_version, PROTO_VERSION, true);
    view.setUint16(INFO_OFF.config_version, CONFIG_VERSION, true);
    view.setUint16(INFO_OFF.config_size, CONFIG_SIZE, true);
    view.setUint16(INFO_OFF.frame_size, FRAME_SIZE, true);
    view.setUint8(INFO_OFF.mode_count, MODE_COUNT);
    view.setUint8(INFO_OFF.key_count, CONFIG_KEYS);
    view.setUint8(INFO_OFF.enc_count, ENC_COUNT);
    view.setUint8(INFO_OFF.macro_slots, MACRO_SLOTS);
    view.setUint8(INFO_OFF.macro_steps, MACRO_STEPS);
    view.setUint8(INFO_OFF.slot_count, STORAGE_SLOTS);
    view.setUint8(INFO_OFF.boot_slot, this.#bootSlot);
    view.setUint8(INFO_OFF.active_slot, this.#activeSlot);
    view.setUint8(INFO_OFF.active_mode, this.#activeMode);
    view.setUint8(INFO_OFF.storage_ok, this.storageOk ? 1 : 0);
    view.setUint8(INFO_OFF.input_idle, this.inputIdle ? 1 : 0);
    view.setUint8(INFO_OFF.xfer_state, this.#state);
    view.setUint16(INFO_OFF.rx_dropped, this.#rxDropped, true);
    data.set(this.#boardId, INFO_OFF.board_id);

    // What board this pretends to be. Configurable rather than hardcoded so a
    // test can drive the UI's response to a board that does have shaft
    // switches without there being such a board to plug in.
    view.setUint8(INFO_OFF.board_model, this.boardModel);
    view.setUint8(INFO_OFF.board_caps, this.boardCaps);
    const name = new TextEncoder().encode(this.boardName);
    data.set(name.subarray(0, INFO_OFF.board_name_len), INFO_OFF.board_name);
    return data;
  }

  #slotInfo(request: Frame): Uint8Array {
    const slot = this.#argSlot(request);
    if (slot === null) return this.#reply(request, STATUS.ERR_ARG);

    const entry = this.#slots[slot]!;
    const data = new Uint8Array(28);
    const view = new DataView(data.buffer);
    view.setUint8(SLOT_OFF.slot, slot);
    view.setUint8(SLOT_OFF.valid, entry.payload ? 1 : 0);
    view.setUint8(SLOT_OFF.is_boot, this.#bootSlot === slot ? 1 : 0);
    view.setUint8(SLOT_OFF.is_active, this.#activeSlot === slot ? 1 : 0);
    view.setUint16(SLOT_OFF.payload_size, entry.payload ? CONFIG_SIZE : 0, true);
    view.setUint32(SLOT_OFF.seq, entry.payload ? entry.seq : 0, true);
    const name = new TextEncoder().encode(entry.name).subarray(0, STORAGE_NAME_LEN);
    data.set(name, SLOT_OFF.name);
    return this.#reply(request, STATUS.OK, 0, data);
  }
}
