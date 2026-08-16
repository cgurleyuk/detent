import { describe, expect, it } from "vitest";
import { crc32 } from "./crc32";

const bytes = (text: string) => new TextEncoder().encode(text);

describe("crc32", () => {
  /*
   * The published check values for reflected CRC-32 (poly 0xEDB88320) -- the
   * variant zlib and Python's binascii produce. These are what tie this
   * implementation to `storage_crc32()` in the firmware; getting a different
   * variant would show up as the device refusing every write with ERR_CRC and
   * nothing explaining why.
   */
  it("matches the standard check vectors", () => {
    expect(crc32(bytes(""))).toBe(0x00000000);
    expect(crc32(bytes("a"))).toBe(0xe8b7be43);
    expect(crc32(bytes("123456789"))).toBe(0xcbf43926);
    expect(crc32(bytes("The quick brown fox jumps over the lazy dog"))).toBe(0x414fa339);
  });

  it("returns an unsigned 32-bit value", () => {
    // "a" hashes to 0xE8B7BE43, which has the high bit set. Without the >>> 0
    // this comes back negative and compares unequal to the same number decoded
    // from a frame -- a bug that would only appear for some payloads.
    const value = crc32(bytes("a"));
    expect(value).toBeGreaterThan(0);
    expect(Number.isInteger(value)).toBe(true);
  });

  it("is order sensitive", () => {
    expect(crc32(new Uint8Array([1, 2]))).not.toBe(crc32(new Uint8Array([2, 1])));
  });

  it("distinguishes trailing zeros from absence", () => {
    expect(crc32(new Uint8Array([1]))).not.toBe(crc32(new Uint8Array([1, 0])));
  });
});
