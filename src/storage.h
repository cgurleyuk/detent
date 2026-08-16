/*
 * Config persistence: profile slots in the spare flash above the firmware.
 *
 * This file is the *on-flash format*, the way config.h is the config format,
 * and it follows the same rules for the same reason -- the desktop app will
 * parse a slot image, so a host compiler must be able to build this header:
 *   - No SDK or TinyUSB includes. FLASH_SECTOR_SIZE is spelled out here as
 *     STORAGE_SECTOR_SIZE and cross-checked against the SDK in storage.c.
 *   - POD, naturally aligned, no bitfields, no enum-typed members, never
 *     __attribute__((packed)).
 *   - Little-endian, inherited from config.h's assumption rather than swapped.
 *
 * The layer below is bytes only: no policy, no printing, no knowledge of what a
 * config means -- exactly like hid.c and midi.c are transport only. Which slot
 * is active and when to write one is config.c's business.
 *
 * Layout, at the top of flash so that the firmware image can grow from the
 * bottom without ever colliding (storage_init() checks that it has not):
 *
 *   base = PICO_FLASH_SIZE_BYTES - STORAGE_REGION_SIZE
 *     base + 0x0000  directory  (which slot boots, slot names)
 *     base + 0x1000  slot 0
 *     base + 0x2000  slot 1
 *     base + 0x3000  slot 2
 *     base + 0x4000  slot 3
 *     base + 0x5000  three spare sectors, for more slots or step 6 scratch
 *
 * One sector per slot, which is what config.h's "under 4096 bytes" assert buys:
 * every write is exactly one erase plus one program, with no read-modify-write
 * of a neighbour's data and so no way for a torn write to damage another slot.
 */

#ifndef DETENT_STORAGE_H
#define DETENT_STORAGE_H

#include "config.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 'D','S','T','O' little-endian. Distinct from CONFIG_MAGIC: a slot sector
 * holds a storage header wrapping a config, and confusing the two would mean
 * reading a payload as its own container. */
#define STORAGE_MAGIC 0x4F545344u

/* Bumped only when this header or the directory changes shape. The config
 * payload carries its own CONFIG_VERSION and is versioned independently. */
#define STORAGE_VERSION 1

#define STORAGE_SLOTS 4
#define STORAGE_NAME_LEN 16

/* RP2040 erase granule. Asserted against the SDK's FLASH_SECTOR_SIZE in
 * storage.c so this copy cannot drift. */
#define STORAGE_SECTOR_SIZE 4096u

/* Directory plus one sector per slot, plus three spare. Sized in whole sectors
 * because the erase granule is the only unit flash has. */
#define STORAGE_REGION_SECTORS 8u
#define STORAGE_REGION_SIZE (STORAGE_REGION_SECTORS * STORAGE_SECTOR_SIZE)

/* --- On-flash structures -------------------------------------------------- */

/*
 * Precedes the config payload in a slot sector. The CRC covers the payload
 * only: the header's own fields are all cross-checked against known constants,
 * so a corrupt header fails a comparison before the CRC is ever needed.
 */
typedef struct {
    uint32_t magic;        /* STORAGE_MAGIC */
    uint16_t version;      /* STORAGE_VERSION */
    uint16_t payload_size; /* sizeof(detent_config_t) at write time */
    uint32_t payload_crc;  /* CRC-32 of the payload_size bytes that follow */
    uint32_t seq;          /* writes to this slot since it was last erased-and-
                            * fresh; diagnostics only, nothing branches on it */
} storage_header_t;

/*
 * The directory sector: what the slots are called and which one boots.
 *
 * Deliberately not part of any slot. Putting "which slot boots" inside a slot
 * would be circular, and switching profiles would mean rewriting a whole
 * config to change one byte.
 */
typedef struct {
    uint32_t magic;   /* STORAGE_MAGIC */
    uint16_t version; /* STORAGE_VERSION */
    uint16_t size;    /* sizeof(storage_dir_t) */
    uint32_t crc;     /* CRC-32 of every byte after this field */
    uint32_t seq;
    uint8_t boot_slot;  /* loaded at power-on; out of range reads as 0 */
    uint8_t slot_count; /* STORAGE_SLOTS at write time */
    uint8_t reserved[26];
    char name[STORAGE_SLOTS][STORAGE_NAME_LEN]; /* NUL-padded, cosmetic */
} storage_dir_t;

/* Where the directory CRC starts covering. */
#define STORAGE_DIR_CRC_FROM offsetof(storage_dir_t, seq)

/* --- API ------------------------------------------------------------------ */

/* Locates the region and checks the firmware image does not reach it. Call
 * before anything else, and before config_init() uses the result. */
void storage_init(void);

/* False when the image has grown into the config region -- every write then
 * refuses rather than erasing code out from under itself. */
bool storage_available(void);

/* Read a slot's header without copying the payload. False if the slot is
 * empty or does not validate. */
bool storage_slot_info(uint8_t slot, storage_header_t *out);

/* Validate a slot in place (header, CRC, then the payload's own magic and
 * version) and only then copy it out. `*out` is untouched on failure, so a
 * failed load cannot corrupt the caller's live config. */
bool storage_read_slot(uint8_t slot, detent_config_t *out);

/* The same container-validated payload, read where it lies in XIP flash rather
 * than copied. NULL when the slot is empty or fails those checks. It exists so
 * a caller can apply its own semantic validation *before* committing 2.2 KB
 * over its live config, without a second 2.2 KB buffer to stage it in. Valid
 * until the next write to that slot. */
const detent_config_t *storage_slot_peek(uint8_t slot);

/* Erase and rewrite one slot, then read it back and re-validate. Blocks for
 * roughly 50 ms with interrupts disabled -- see storage.c for why that is
 * survivable and what the caller must guarantee first. */
bool storage_write_slot(uint8_t slot, const detent_config_t *in);

/* Erase a slot back to "empty", which is what a fresh device looks like. */
bool storage_erase_slot(uint8_t slot);

/* False when the directory is absent or corrupt; the caller then treats boot
 * slot 0 with empty names as the answer, which is the fresh-device case. */
bool storage_read_dir(storage_dir_t *out);

/* Read-modify-write helpers, so nobody outside this file has to know that the
 * directory is a whole sector. Both rebuild a defaulted directory when the
 * existing one does not validate. */
bool storage_set_boot_slot(uint8_t slot);
bool storage_set_name(uint8_t slot, const char *name);

/* Reflected CRC-32 (poly 0xEDB88320), the usual one. Exposed because step 6's
 * wire protocol wants the same check over the same bytes. */
uint32_t storage_crc32(const void *data, size_t len);

/* --- Layout guarantees ---------------------------------------------------- */

static_assert(sizeof(storage_header_t) == 16, "storage header is wire format");
static_assert(sizeof(storage_dir_t) == 108, "storage directory is wire format");
static_assert(offsetof(storage_header_t, payload_crc) == 8, "header crc offset is wire format");
static_assert(offsetof(storage_dir_t, boot_slot) == 16, "boot_slot offset is wire format");

/* The whole point of config.h's 4096-byte ceiling: header and payload share one
 * erase granule, so a slot write is a single erase plus a single program. */
static_assert(sizeof(storage_header_t) + sizeof(detent_config_t) <= STORAGE_SECTOR_SIZE,
              "a slot must be one flash sector");
static_assert(sizeof(storage_dir_t) <= STORAGE_SECTOR_SIZE, "directory must be one flash sector");
static_assert(STORAGE_REGION_SECTORS >= STORAGE_SLOTS + 1u, "region needs a sector per slot plus the directory");

#endif /* DETENT_STORAGE_H */
