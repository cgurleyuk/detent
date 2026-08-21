/**
 * Reflected CRC-32, polynomial 0xEDB88320 -- the ordinary one, as produced by
 * zlib's `crc32` and Python's `binascii.crc32`.
 *
 * It has to be exactly that, because three places already agree on it and this
 * is the fourth: `storage_crc32()` in the firmware checks a flash slot with it,
 * `PROTO_CMD_READ_BEGIN` returns it over the staged config, and
 * `PROTO_CMD_WRITE_BEGIN` declares it over the payload the host is about to
 * send. A different variant would not fail loudly -- it would look like the
 * device rejecting every write with ERR_CRC.
 */

/** Byte-at-a-time table, built once. 1 KB of memory to avoid eight shifts per
 *  byte over a 3288-byte config, fifty-nine times per read. */
const TABLE: Uint32Array = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) {
      c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    table[n] = c >>> 0;
  }
  return table;
})();

/**
 * CRC-32 of `bytes`, as an unsigned 32-bit number.
 *
 * The `>>> 0` at the end matters: JavaScript's bitwise operators produce signed
 * 32-bit values, so without it a CRC with the high bit set comes back negative
 * and compares unequal to the same number decoded from a frame.
 */
export function crc32(bytes: Uint8Array): number {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) {
    c = TABLE[(c ^ bytes[i]!) & 0xff]! ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}
