import { describe, expect, it } from "vitest";
import { CMD, DATA_SIZE, FRAME_SIZE, HEADER_SIZE, STATUS } from "./constants";
import { FrameError, decodeFrame, encodeFrame, statusName } from "./frame";

describe("encodeFrame", () => {
  it("always produces exactly one interrupt packet", () => {
    expect(encodeFrame({ cmd: CMD.HELLO, seq: 0 })).toHaveLength(FRAME_SIZE);
    expect(encodeFrame({ cmd: CMD.NAME, seq: 7, data: new Uint8Array(DATA_SIZE) })).toHaveLength(
      FRAME_SIZE,
    );
  });

  it("lays the header out little-endian at the documented offsets", () => {
    const frame = encodeFrame({ cmd: 0x11, seq: 0x22, arg: 0x0102, data: new Uint8Array(3) });
    expect(frame[0]).toBe(0x11); // cmd
    expect(frame[1]).toBe(0x22); // seq
    expect(frame[2]).toBe(0); // status is zero in a request
    expect(frame[3]).toBe(0); // flags
    expect([frame[4], frame[5]]).toEqual([0x02, 0x01]); // arg, LE
    expect([frame[6], frame[7]]).toEqual([3, 0]); // len, LE
  });

  it("zero-pads the payload", () => {
    const frame = encodeFrame({ cmd: CMD.STATUS, seq: 0, data: new Uint8Array([9]) });
    expect(frame[HEADER_SIZE]).toBe(9);
    expect(frame.slice(HEADER_SIZE + 1).every((b) => b === 0)).toBe(true);
  });

  it("refuses a payload larger than a frame can carry", () => {
    expect(() => encodeFrame({ cmd: 1, seq: 0, data: new Uint8Array(DATA_SIZE + 1) })).toThrow(
      FrameError,
    );
  });
});

describe("decodeFrame", () => {
  it("round-trips through encode", () => {
    const data = new Uint8Array([1, 2, 3, 4, 5]);
    const frame = decodeFrame(encodeFrame({ cmd: CMD.READ_CHUNK, seq: 0x5a, arg: 40, data }));
    expect(frame).toMatchObject({ cmd: CMD.READ_CHUNK, seq: 0x5a, arg: 40, len: 5 });
    expect(Array.from(frame.data)).toEqual([1, 2, 3, 4, 5]);
  });

  it("trims the padding to len", () => {
    const frame = decodeFrame(encodeFrame({ cmd: 1, seq: 0, data: new Uint8Array([7, 7]) }));
    expect(frame.data).toHaveLength(2);
  });

  it("copies the payload rather than aliasing the receive buffer", () => {
    // The transport is free to reuse its buffer once the event returns, so a
    // subarray here would decay into whatever arrived next.
    const bytes = encodeFrame({ cmd: 1, seq: 0, data: new Uint8Array([1, 2, 3]) });
    const frame = decodeFrame(bytes);
    bytes.fill(0xff);
    expect(Array.from(frame.data)).toEqual([1, 2, 3]);
  });

  it("rejects a short report", () => {
    expect(() => decodeFrame(new Uint8Array(FRAME_SIZE - 1))).toThrow(FrameError);
  });

  it("rejects a len larger than a frame can hold", () => {
    // A device claiming more payload than exists would otherwise produce a
    // short `data` and a confusing failure much further downstream.
    const bytes = new Uint8Array(FRAME_SIZE);
    new DataView(bytes.buffer).setUint16(6, DATA_SIZE + 1, true);
    expect(() => decodeFrame(bytes)).toThrow(FrameError);
  });

  it("reads a frame that is not at offset 0 of its buffer", () => {
    // WebHID hands over a DataView into a larger buffer, so byteOffset is not
    // always zero.
    const backing = new Uint8Array(FRAME_SIZE * 2);
    backing.set(encodeFrame({ cmd: CMD.APPLY, seq: 3, arg: 9 }), FRAME_SIZE);
    const frame = decodeFrame(backing.subarray(FRAME_SIZE));
    expect(frame).toMatchObject({ cmd: CMD.APPLY, seq: 3, arg: 9 });
  });
});

describe("statusName", () => {
  it("uses the names proto.h gives", () => {
    expect(statusName(STATUS.OK)).toBe("OK");
    expect(statusName(STATUS.ERR_BUSY)).toBe("ERR_BUSY");
    expect(statusName(STATUS.ERR_SLOT_EMPTY)).toBe("ERR_SLOT_EMPTY");
  });

  it("falls back to hex for a value it does not know", () => {
    expect(statusName(0x7f)).toBe("0x7f");
  });
});
