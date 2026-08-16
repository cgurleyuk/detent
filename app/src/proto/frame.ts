/**
 * `proto_frame_t` on and off the wire.
 *
 * One frame is exactly one 64-byte full-speed interrupt packet: an 8-byte
 * header and 56 bytes of payload. Every offset comes from the generated
 * constants rather than from literals here, so a header change moves this file
 * without editing it.
 *
 * Little-endian throughout, inherited from `config.h` rather than byte-swapped:
 * the RP2040 is little-endian and so is every host this will talk to.
 */

import { DATA_SIZE, FRAME_OFF, FRAME_SIZE, HEADER_SIZE, STATUS_NAME } from "./constants";

export interface Frame {
  cmd: number;
  seq: number;
  /** `enum proto_status`. Zero and ignored in a request. */
  status: number;
  /** Reserved; must be zero. A non-zero value earns `ERR_FLAGS`. */
  flags: number;
  /** Chunk index, slot, or byte count, depending on the verb. */
  arg: number;
  /** Valid bytes in `data`. */
  len: number;
  /** Exactly `len` bytes -- decode trims the padding the device sent. */
  data: Uint8Array;
}

export interface FrameInit {
  cmd: number;
  seq: number;
  arg?: number;
  flags?: number;
  data?: Uint8Array;
}

/** Raised when a frame cannot be built or read at all, as opposed to a frame
 *  that arrived fine and carried a refusal. */
export class FrameError extends Error {}

/**
 * Build one 64-byte request. Always full length and zero-padded: the OUT
 * endpoint's packet size is 64, and a short report is not something the device
 * has a way to interpret.
 */
export function encodeFrame(init: FrameInit): Uint8Array {
  const data = init.data ?? new Uint8Array(0);
  if (data.length > DATA_SIZE) {
    throw new FrameError(`${data.length} bytes of payload, max ${DATA_SIZE}`);
  }

  const bytes = new Uint8Array(FRAME_SIZE);
  const view = new DataView(bytes.buffer);

  view.setUint8(FRAME_OFF.cmd, init.cmd);
  view.setUint8(FRAME_OFF.seq, init.seq);
  view.setUint8(FRAME_OFF.status, 0); // zero in a request; the device fills it in
  view.setUint8(FRAME_OFF.flags, init.flags ?? 0);
  view.setUint16(FRAME_OFF.arg, init.arg ?? 0, true);
  view.setUint16(FRAME_OFF.len, data.length, true);
  bytes.set(data, FRAME_OFF.data);

  return bytes;
}

/**
 * Read one response.
 *
 * `len` is taken at face value only after being checked against the frame: a
 * device that claimed more payload than a frame can hold would otherwise
 * produce a short `data` and a confusing failure much later.
 */
export function decodeFrame(bytes: Uint8Array): Frame {
  if (bytes.length < FRAME_SIZE) {
    throw new FrameError(`got ${bytes.length} bytes, expected ${FRAME_SIZE}`);
  }

  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const len = view.getUint16(FRAME_OFF.len, true);
  if (len > DATA_SIZE) {
    throw new FrameError(`frame claims ${len} payload bytes, max ${DATA_SIZE}`);
  }

  return {
    cmd: view.getUint8(FRAME_OFF.cmd),
    seq: view.getUint8(FRAME_OFF.seq),
    status: view.getUint8(FRAME_OFF.status),
    flags: view.getUint8(FRAME_OFF.flags),
    arg: view.getUint16(FRAME_OFF.arg, true),
    len,
    // A copy, not a subarray: the caller keeps this past the next report, and
    // the transport is free to reuse its receive buffer.
    data: bytes.slice(HEADER_SIZE, HEADER_SIZE + len),
  };
}

/** The name `proto.h` gives a status value, for error messages. */
export function statusName(status: number): string {
  return STATUS_NAME[status] ?? `0x${status.toString(16).padStart(2, "0")}`;
}
