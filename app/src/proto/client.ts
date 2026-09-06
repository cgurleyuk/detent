/**
 * The protocol client: verbs in, decoded answers out.
 *
 * Strictly synchronous against the device -- one request in flight, exactly one
 * response out, never an unsolicited frame. `proto.h` guarantees that shape, so
 * this is a loop rather than a race, and commands 0x80..0xFF are reserved for a
 * device-originated direction that does not exist yet.
 *
 * A second implementation of what `scripts/detent_proto.py` does, and
 * deliberately so: the two are run against the same assertions (see
 * `client.contract.test.ts`), which is what says both are right.
 */

import {
  CHUNKS,
  CMD,
  CONFIG_SIZE,
  CONFIG_VERSION,
  DATA_SIZE,
  FAULT_TEXT,
  INFO_OFF,
  PROTO_VERSION,
  SLOT_OFF,
  STATUS,
  STORAGE_NAME_LEN,
  FRAME_SIZE,
} from "./constants";
import { crc32 } from "./crc32";
import { decodeFrame, encodeFrame, statusName, type Frame } from "./frame";
import { TransportError, type Transport } from "./transport";

/* --- Errors ---------------------------------------------------------------- */

export interface Fault {
  code: number;
  /** Byte offset of the offending field within the config. This is what lets
   *  the editor point at the exact cell -- `config_fault_t` exists for it. */
  offset: number;
}

/** The device answered, and refused. Distinct from `TransportError`, which
 *  means the device never answered at all. */
export class ProtoError extends Error {
  readonly verb: string;
  readonly status: number;
  readonly fault: Fault | null;

  constructor(verb: string, status: number, fault: Fault | null = null) {
    let text = `${verb}: ${statusName(status)}`;
    if (fault) {
      const what = FAULT_TEXT[fault.code] ?? `fault ${fault.code}`;
      text += ` (${what} at offset ${fault.offset})`;
    }
    super(text);
    this.name = "ProtoError";
    this.verb = verb;
    this.status = status;
    this.fault = fault;
  }
}

export class TimeoutError extends Error {}

/* --- Payload shapes -------------------------------------------------------- */

/** `proto_info_t`: the answer to HELLO and STATUS. */
export interface DeviceInfo {
  protoVersion: number;
  configVersion: number;
  configSize: number;
  frameSize: number;
  modeCount: number;
  keyCount: number;
  encCount: number;
  macroSlots: number;
  macroSteps: number;
  slotCount: number;
  bootSlot: number;
  /** `SLOT_NONE` means the board is running the compiled defaults. */
  activeSlot: number;
  activeMode: number;
  /** False means the firmware image has grown into the config region and every
   *  flash verb will refuse. */
  storageOk: boolean;
  /** False means a key is held, a shaft switch is down or a macro is playing --
   *  APPLY and the flash verbs will refuse with ERR_BUSY. */
  inputIdle: boolean;
  xferState: number;
  /** Frames the device dropped from a full receive ring. Non-zero means a host
   *  sent without waiting for the answer. */
  rxDropped: number;
  /** The flash unique ID, so two boards on one machine can be told apart. */
  boardId: string;

  /** Which board this is: one of `BOARD.*`. 0 from a firmware built before the
   *  field existed, which is the same thing as "unknown". */
  boardModel: number;
  /** `CAP.*` bits: which optional inputs this board actually has. The counts
   *  above say how many inputs the config has *room* for; this says which of
   *  them exist, and they are not the same question -- `enc_sw` is a real
   *  binding table on every board and hardware on only some. */
  boardCaps: number;
  /** The board's display name, e.g. "detent rev A". Empty if the firmware
   *  predates the field. */
  boardName: string;
}

/** True if the board on the other end has the given `CAP.*` bit. */
export function hasCap(info: DeviceInfo | null, cap: number): boolean {
  return info != null && (info.boardCaps & cap) !== 0;
}

/** `proto_slot_t`: one flash profile slot's metadata. */
export interface SlotInfo {
  slot: number;
  valid: boolean;
  isBoot: boolean;
  isActive: boolean;
  payloadSize: number;
  /** Writes since the slot was last fresh. Diagnostics only. */
  seq: number;
  name: string;
}

/* --- Timing ---------------------------------------------------------------- */

/**
 * The verbs that erase and program a flash sector. Each stalls the device for
 * roughly 50 ms with interrupts off, and no response can leave during that, so
 * `proto.h` asks a host to allow at least a second.
 *
 * `SLOT_READ_BEGIN` is deliberately not here despite the name: it reads flash
 * where it lies through XIP and programs nothing, so it is as fast as any other
 * read.
 */
const SLOW_VERBS: ReadonlySet<number> = new Set([
  CMD.SAVE,
  CMD.USE,
  CMD.ERASE,
  CMD.NAME,
  CMD.SLOT_WRITE,
]);
const SLOW_TIMEOUT_MS = 1500;
const FAST_TIMEOUT_MS = 250;

/* --- Decoding -------------------------------------------------------------- */

function view(data: Uint8Array): DataView {
  return new DataView(data.buffer, data.byteOffset, data.byteLength);
}

/** NUL-padded fixed-width label -> string. Stops at the first NUL, so a slot
 *  that was renamed shorter does not show the tail of its old name. */
function decodeName(data: Uint8Array, offset: number, length: number): string {
  const bytes = data.subarray(offset, offset + length);
  const end = bytes.indexOf(0);
  return new TextDecoder().decode(end === -1 ? bytes : bytes.subarray(0, end));
}

export function decodeInfo(data: Uint8Array): DeviceInfo {
  const v = view(data);
  const id = data.subarray(INFO_OFF.board_id, INFO_OFF.board_id + INFO_OFF.board_id_len);
  return {
    protoVersion: v.getUint16(INFO_OFF.proto_version, true),
    configVersion: v.getUint16(INFO_OFF.config_version, true),
    configSize: v.getUint16(INFO_OFF.config_size, true),
    frameSize: v.getUint16(INFO_OFF.frame_size, true),
    modeCount: v.getUint8(INFO_OFF.mode_count),
    keyCount: v.getUint8(INFO_OFF.key_count),
    encCount: v.getUint8(INFO_OFF.enc_count),
    macroSlots: v.getUint8(INFO_OFF.macro_slots),
    macroSteps: v.getUint8(INFO_OFF.macro_steps),
    slotCount: v.getUint8(INFO_OFF.slot_count),
    bootSlot: v.getUint8(INFO_OFF.boot_slot),
    activeSlot: v.getUint8(INFO_OFF.active_slot),
    activeMode: v.getUint8(INFO_OFF.active_mode),
    storageOk: v.getUint8(INFO_OFF.storage_ok) !== 0,
    inputIdle: v.getUint8(INFO_OFF.input_idle) !== 0,
    xferState: v.getUint8(INFO_OFF.xfer_state),
    rxDropped: v.getUint16(INFO_OFF.rx_dropped, true),
    boardId: Array.from(id, (b) => b.toString(16).padStart(2, "0")).join(""),

    // Appended past board_id, so a firmware built before these existed sends a
    // shorter payload. Absent reads as 0 / "" -- an unknown model with no
    // optional hardware, which is the safe thing to draw.
    boardModel: data.length > INFO_OFF.board_model ? v.getUint8(INFO_OFF.board_model) : 0,
    boardCaps: data.length > INFO_OFF.board_caps ? v.getUint8(INFO_OFF.board_caps) : 0,
    boardName:
      data.length >= INFO_OFF.board_name + INFO_OFF.board_name_len
        ? decodeName(data, INFO_OFF.board_name, INFO_OFF.board_name_len)
        : "",
  };
}

export function decodeSlot(data: Uint8Array): SlotInfo {
  const v = view(data);
  return {
    slot: v.getUint8(SLOT_OFF.slot),
    valid: v.getUint8(SLOT_OFF.valid) !== 0,
    isBoot: v.getUint8(SLOT_OFF.is_boot) !== 0,
    isActive: v.getUint8(SLOT_OFF.is_active) !== 0,
    payloadSize: v.getUint16(SLOT_OFF.payload_size, true),
    seq: v.getUint32(SLOT_OFF.seq, true),
    name: decodeName(data, SLOT_OFF.name, SLOT_OFF.name_len),
  };
}

/* --- The client ------------------------------------------------------------ */

export interface RequestOptions {
  arg?: number;
  data?: Uint8Array;
  flags?: number;
  timeoutMs?: number;
  /** Send this byte as the command instead of `cmd`. Only for the contract
   *  test, which has to provoke ERR_CMD with a value no verb uses. */
  rawCmd?: number;
}

export class DetentClient {
  readonly transport: Transport;

  #seq = 0;
  #pending: {
    seq: number;
    verb: string;
    resolve: (frame: Frame) => void;
    reject: (error: Error) => void;
    timer: ReturnType<typeof setTimeout>;
  } | null = null;

  constructor(transport: Transport) {
    this.transport = transport;
    transport.setReceiver((bytes) => this.#onFrame(bytes));
  }

  #onFrame(bytes: Uint8Array): void {
    const pending = this.#pending;
    if (!pending) {
      return; // nothing asked for this; the protocol says it should not exist
    }

    let frame: Frame;
    try {
      frame = decodeFrame(bytes);
    } catch (error) {
      this.#settle(() => pending.reject(error as Error));
      return;
    }

    /*
     * Drop anything whose seq does not match. This is load-bearing, not
     * defensive: without it, one timed-out request leaves its late answer in
     * the pipe, every following reply is one frame out of phase, and the
     * symptom is data corruption over a USB cable -- which is a miserable thing
     * to debug. `seq` exists in the header for precisely this.
     */
    if (frame.seq !== pending.seq) {
      return;
    }

    this.#settle(() => pending.resolve(frame));
  }

  #settle(finish: () => void): void {
    if (this.#pending) {
      clearTimeout(this.#pending.timer);
      this.#pending = null;
    }
    finish();
  }

  /** One request, one response. Rejects with `ProtoError` on a refusal. */
  async request(verb: string, cmd: number, options: RequestOptions = {}): Promise<Frame> {
    if (this.#pending) {
      throw new TransportError(
        `${verb}: a ${this.#pending.verb} request is still in flight. ` +
          `This client is strictly one at a time, because the device is.`,
      );
    }

    const seq = this.#seq;
    this.#seq = (this.#seq + 1) & 0xff;

    const timeoutMs =
      options.timeoutMs ?? (SLOW_VERBS.has(cmd) ? SLOW_TIMEOUT_MS : FAST_TIMEOUT_MS);

    const frame = encodeFrame({
      cmd: options.rawCmd ?? cmd,
      seq,
      arg: options.arg,
      flags: options.flags,
      data: options.data,
    });

    const answer = new Promise<Frame>((resolve, reject) => {
      this.#pending = {
        seq,
        verb,
        resolve,
        reject,
        timer: setTimeout(() => {
          this.#pending = null;
          reject(new TimeoutError(`${verb}: no answer in ${timeoutMs} ms`));
        }, timeoutMs),
      };
    });

    try {
      await this.transport.send(frame);
    } catch (error) {
      this.#settle(() => {});
      throw error;
    }

    const reply = await answer;

    if (reply.status !== STATUS.OK) {
      let fault: Fault | null = null;
      // ERR_INVALID is the one status that carries a payload: a config_fault_t
      // naming the byte that was rejected.
      if (reply.status === STATUS.ERR_INVALID && reply.len >= 4) {
        const v = view(reply.data);
        fault = { code: v.getUint16(0, true), offset: v.getUint16(2, true) };
      }
      throw new ProtoError(verb, reply.status, fault);
    }

    return reply;
  }

  /* --- Session ------------------------------------------------------------ */

  /**
   * Identify, and abandon any transfer in progress. The host's resync
   * primitive, and the first thing to send after opening a device or timing
   * out.
   *
   * `check` compares the four scalars the device reports against what this
   * checkout was built from. VID/PID cannot establish identity -- they are the
   * stock Pico ones -- so a successful HELLO is what actually says this is a
   * detent, and this is the arbiter `webhid.ts` defers to.
   */
  async hello(check = true): Promise<DeviceInfo> {
    const info = decodeInfo((await this.request("hello", CMD.HELLO)).data);
    if (check) {
      const mismatches: string[] = [];
      const expect = (what: string, got: number, want: number) => {
        if (got !== want) mismatches.push(`${what}: device ${got}, this app ${want}`);
      };
      expect("protocol version", info.protoVersion, PROTO_VERSION);
      expect("config version", info.configVersion, CONFIG_VERSION);
      expect("config size", info.configSize, CONFIG_SIZE);
      expect("frame size", info.frameSize, FRAME_SIZE);
      if (mismatches.length) {
        throw new Error(
          `the board is not running this firmware -- ${mismatches.join("; ")}. ` +
            `Reflash it, or use a build of this app from the matching revision.`,
        );
      }
    }
    return info;
  }

  /** The same `proto_info_t`, without resetting a transfer. Cheap enough to
   *  poll for liveness and for `activeMode` / `inputIdle`. */
  async status(): Promise<DeviceInfo> {
    return decodeInfo((await this.request("status", CMD.STATUS)).data);
  }

  /* --- Reading ------------------------------------------------------------- */

  /**
   * Snapshot the live config and return its CRC-32 without fetching a byte of
   * it.
   *
   * One frame, and it is the whole drift check: the console can edit the config
   * behind this app's back, so before overwriting the device the app compares
   * this against the CRC of what it last read.
   */
  /**
   * Stage the live config and report its size and CRC without sending it.
   *
   * `slot` stages a *stored* slot instead, which changes nothing about what the
   * board is running -- that is the whole point of the verb. Chunks come back
   * through the same READ_CHUNK either way, because the device stages into one
   * buffer regardless of where the bytes came from.
   */
  async readBegin(slot?: number): Promise<{ size: number; crc: number }> {
    const reply =
      slot === undefined
        ? await this.request("read_begin", CMD.READ_BEGIN)
        : await this.request("slot_read_begin", CMD.SLOT_READ_BEGIN, { arg: slot });
    return { size: reply.arg, crc: view(reply.data).getUint32(0, true) };
  }

  /**
   * Read a whole config: the live one, or a stored slot when `slot` is given.
   *
   * The snapshot is frozen at BEGIN, so chunks may be fetched in any order and
   * a retry costs nothing.
   */
  async readConfig(slot?: number): Promise<Uint8Array> {
    const { size, crc } = await this.readBegin(slot);
    if (size !== CONFIG_SIZE) {
      throw new Error(`device staged ${size} bytes, expected ${CONFIG_SIZE}`);
    }

    const out = new Uint8Array(CONFIG_SIZE);
    let filled = 0;
    for (let i = 0; i < CHUNKS; i++) {
      const reply = await this.request("read_chunk", CMD.READ_CHUNK, { arg: i });
      if (reply.arg !== i) {
        throw new Error(`asked for chunk ${i}, got ${reply.arg}`);
      }
      out.set(reply.data, filled);
      filled += reply.len;
    }
    if (filled !== CONFIG_SIZE) {
      throw new Error(`assembled ${filled} bytes, expected ${CONFIG_SIZE}`);
    }

    const got = crc32(out);
    if (got !== crc) {
      throw new Error(
        `CRC mismatch: device said 0x${crc.toString(16)}, assembled 0x${got.toString(16)}`,
      );
    }
    return out;
  }

  /* --- Writing ------------------------------------------------------------- */

  /**
   * Stage a config. Nothing on the device changes until `apply()` -- which is
   * why every way this can fail costs nothing.
   */
  async writeConfig(config: Uint8Array, declaredCrc?: number): Promise<void> {
    if (config.length !== CONFIG_SIZE) {
      throw new Error(`${config.length} bytes, expected ${CONFIG_SIZE}`);
    }

    // `declaredCrc` exists so the contract test can declare a CRC that does not
    // match the bytes and check the device refuses -- the same escape hatch
    // `detent_proto.py`'s write_config(crc=...) has, and for the same reason.
    // Nothing else should pass it.
    const crc = new Uint8Array(4);
    new DataView(crc.buffer).setUint32(0, declaredCrc ?? crc32(config), true);
    await this.request("write_begin", CMD.WRITE_BEGIN, { arg: config.length, data: crc });

    // Strictly sequential, and the device enforces it: the staging buffer can
    // then never hold a config with holes in it.
    for (let i = 0; i < CHUNKS; i++) {
      const chunk = config.subarray(i * DATA_SIZE, Math.min((i + 1) * DATA_SIZE, CONFIG_SIZE));
      await this.request("write_chunk", CMD.WRITE_CHUNK, { arg: i, data: chunk });
    }
  }

  /**
   * Commit what is staged: CRC checked, `config_validate()` run, and only then
   * copied into the live config. RAM only -- nothing persists until `save()`.
   *
   * Refuses with ERR_BUSY while a key is held or a macro is playing, because
   * applying drops every latched binding and stops the macro player.
   */
  async apply(): Promise<void> {
    await this.request("apply", CMD.APPLY);
  }

  /** Discard any transfer in progress. Never fails. */
  async abort(): Promise<void> {
    await this.request("abort", CMD.ABORT);
  }

  /** Reload the compiled defaults into the live config. RAM only. */
  async defaults(): Promise<void> {
    await this.request("defaults", CMD.DEFAULTS);
  }

  /* --- Slots --------------------------------------------------------------- */

  async slotInfo(slot: number): Promise<SlotInfo> {
    return decodeSlot((await this.request("slot_info", CMD.SLOT_INFO, { arg: slot })).data);
  }

  /** Persist the live config to a slot. Flash write: allow a second. */
  async save(slot: number): Promise<void> {
    await this.request("save", CMD.SAVE, { arg: slot });
  }

  /**
   * Commit the staged config straight into a slot's flash.
   *
   * The write-side twin of `readConfig(slot)`, and an alternative to `apply()`
   * rather than a step after it: same CRC and same validation, but the live
   * config, the active slot and the boot slot all stay where they are. That is
   * what lets this app edit a profile the board is not running -- and what
   * makes it not `save()`, which persists what the board *is* running and
   * re-homes the active slot onto the slot it wrote. Flash write.
   */
  async slotWrite(slot: number): Promise<void> {
    await this.request("slot_write", CMD.SLOT_WRITE, { arg: slot });
  }

  /** Load a slot into the live config. No flash write. */
  async load(slot: number): Promise<void> {
    await this.request("load", CMD.LOAD, { arg: slot });
  }

  /** Load a slot and make it the one that boots. Flash write. */
  async use(slot: number): Promise<void> {
    await this.request("use", CMD.USE, { arg: slot });
  }

  async erase(slot: number): Promise<void> {
    await this.request("erase", CMD.ERASE, { arg: slot });
  }

  /** Label a slot. The name is NUL-padded to `STORAGE_NAME_LEN` and truncated
   *  if longer, which is what the firmware stores. */
  async name(slot: number, label: string): Promise<void> {
    const padded = new Uint8Array(STORAGE_NAME_LEN);
    padded.set(new TextEncoder().encode(label).subarray(0, STORAGE_NAME_LEN));
    await this.request("name", CMD.NAME, { arg: slot, data: padded });
  }
}
