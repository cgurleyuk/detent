#include "storage.h"

#include "hardware/flash.h"
#include "pico/flash.h"
#include "pico/stdlib.h"

#include <string.h>

/* The copy in storage.h exists so a host tool can compile that header without
 * the SDK. This is where the two are held together. */
static_assert(STORAGE_SECTOR_SIZE == FLASH_SECTOR_SIZE, "sector size must match the SDK");

/* Top of flash, growing down from the end; the image grows up from 0. Both
 * numbers come from the board header (boards/detent.h sets PICO_FLASH_SIZE_BYTES
 * twice, once for CMake and once for C -- see ai/learnings.md). */
#define STORAGE_BASE_OFFSET ((uint32_t)PICO_FLASH_SIZE_BYTES - STORAGE_REGION_SIZE)

#define SLOT_OFFSET(n) (STORAGE_BASE_OFFSET + (1u + (uint32_t)(n)) * STORAGE_SECTOR_SIZE)
#define DIR_OFFSET STORAGE_BASE_OFFSET

/* Provided by the SDK's linker script (pico_standard_link). Its value is an
 * absolute XIP address one byte past the end of the image. */
extern char __flash_binary_end;

/* Timeout for flash_safe_execute()'s enter/exit handshake with the other core.
 * There is no other core here, so this is only reached if something has gone
 * badly wrong; it is a bound, not a budget. */
#define FLASH_ENTER_EXIT_TIMEOUT_MS 1000

static bool region_usable;

/*
 * One erase-and-program staged here rather than assembled on the stack. Two
 * reasons: PICO_STACK_SIZE is 2 KB by default and a config alone is 2264 bytes,
 * and programming the whole sector in one call keeps the header from sharing a
 * 256-byte page with payload bytes -- there is no window in which a page
 * carrying a valid magic has been written but the payload behind it has not.
 */
static uint8_t sector_buf[STORAGE_SECTOR_SIZE];

typedef struct {
    uint32_t offset;
    bool program; /* false = erase only */
} flash_op_t;

/*
 * Runs with interrupts disabled and XIP torn down, so it must not touch flash
 * for code or data and must not print. Marked __not_in_flash_func even though
 * flash_range_erase() restores XIP before it returns: relying on that ordering
 * for our own instruction fetches is not worth the 30 bytes of RAM.
 *
 * The stall is real -- a 4 KB sector erase on the W25Q32 is tens of
 * milliseconds, during which pico_stdio_usb's IRQ cannot run tud_task(). USB
 * tolerates that: the host sees NAKs, not a dead device. What it does not
 * tolerate is being starved indefinitely, which is why writes are one-shot and
 * driven by an explicit console command rather than anything periodic.
 */
static void __not_in_flash_func(flash_op)(void *param) {
    const flash_op_t *op = (const flash_op_t *)param;

    flash_range_erase(op->offset, STORAGE_SECTOR_SIZE);
    if (op->program) {
        flash_range_program(op->offset, sector_buf, STORAGE_SECTOR_SIZE);
    }
}

static bool run_flash_op(uint32_t offset, bool program) {
    if (!region_usable) {
        return false;
    }
    flash_op_t op = { .offset = offset, .program = program };
    return flash_safe_execute(flash_op, &op, FLASH_ENTER_EXIT_TIMEOUT_MS) == PICO_OK;
}

/* Read side: the region is memory-mapped, so a slot is just a pointer. */
static const uint8_t *flash_at(uint32_t offset) {
    return (const uint8_t *)(XIP_BASE + offset);
}

/* --- CRC ------------------------------------------------------------------ */

uint32_t storage_crc32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;

    /*
     * Bitwise, no lookup table. 2264 bytes is ~18k iterations, well under a
     * millisecond at 125 MHz and only ever on an explicit save or load -- not
     * worth 1 KB of table, and definitely not worth the DMA sniffer.
     */
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return ~crc;
}

/* --- Init ----------------------------------------------------------------- */

void storage_init(void) {
    uint32_t image_end = (uint32_t)((uintptr_t)&__flash_binary_end - XIP_BASE);

    /*
     * Nothing at link time stops the image from growing into the region -- there
     * is no custom linker script here, and adding one to carve out 32 KB would
     * be a bigger lever than the problem deserves. Checking once at boot turns
     * "silently erase your own code" into "refuse, and say so".
     */
    region_usable = image_end <= STORAGE_BASE_OFFSET;
}

bool storage_available(void) {
    return region_usable;
}

/* --- Slots ---------------------------------------------------------------- */

static bool slot_valid(uint8_t slot) {
    return slot < STORAGE_SLOTS;
}

/*
 * Validate a slot where it lies. Order matters: the cheap constant comparisons
 * come first so an erased sector (all 0xFF) is rejected on magic without
 * CRC-ing 4 KB of nothing, and payload_size is checked before it is used as a
 * length.
 */
static const detent_config_t *slot_payload(uint8_t slot, storage_header_t *hdr_out) {
    if (!slot_valid(slot) || !region_usable) {
        return NULL;
    }

    const uint8_t *sector = flash_at(SLOT_OFFSET(slot));
    storage_header_t hdr;
    memcpy(&hdr, sector, sizeof(hdr));

    if (hdr.magic != STORAGE_MAGIC || hdr.version != STORAGE_VERSION ||
        hdr.payload_size != sizeof(detent_config_t)) {
        return NULL;
    }

    const uint8_t *payload = sector + sizeof(storage_header_t);
    if (storage_crc32(payload, hdr.payload_size) != hdr.payload_crc) {
        return NULL;
    }

    /* The container checks out; now ask the payload whether it is a config this
     * firmware understands. A slot written by a newer build is rejected here
     * rather than acted on. */
    const detent_config_t *cfg = (const detent_config_t *)(const void *)payload;
    if (cfg->magic != CONFIG_MAGIC || cfg->version != CONFIG_VERSION ||
        cfg->size != sizeof(detent_config_t)) {
        return NULL;
    }

    if (hdr_out) {
        *hdr_out = hdr;
    }
    return cfg;
}

bool storage_slot_info(uint8_t slot, storage_header_t *out) {
    return slot_payload(slot, out) != NULL;
}

const detent_config_t *storage_slot_peek(uint8_t slot) {
    return slot_payload(slot, NULL);
}

bool storage_read_slot(uint8_t slot, detent_config_t *out) {
    const detent_config_t *cfg = slot_payload(slot, NULL);
    if (!cfg) {
        return false;
    }
    memcpy(out, cfg, sizeof(*out));
    return true;
}

bool storage_write_slot(uint8_t slot, const detent_config_t *in) {
    if (!slot_valid(slot) || !region_usable) {
        return false;
    }

    /* Continue the slot's own counter when there is one to continue. It buys
     * nothing at runtime and everything when someone asks "did that save
     * actually happen?". */
    storage_header_t old;
    uint32_t seq = storage_slot_info(slot, &old) ? old.seq + 1u : 1u;

    storage_header_t hdr = {
        .magic = STORAGE_MAGIC,
        .version = STORAGE_VERSION,
        .payload_size = (uint16_t)sizeof(detent_config_t),
        .payload_crc = storage_crc32(in, sizeof(*in)),
        .seq = seq,
    };

    /* 0xFF is what an erased sector reads as, so the unused tail costs nothing
     * to program and the image is identical either way. */
    memset(sector_buf, 0xFF, sizeof(sector_buf));
    memcpy(sector_buf, &hdr, sizeof(hdr));
    memcpy(sector_buf + sizeof(hdr), in, sizeof(*in));

    if (!run_flash_op(SLOT_OFFSET(slot), true)) {
        return false;
    }

    /* Read back through the same validator the boot path uses. A write that
     * reports success is a write that would survive a power cycle. */
    return storage_slot_info(slot, NULL);
}

bool storage_erase_slot(uint8_t slot) {
    if (!slot_valid(slot)) {
        return false;
    }
    return run_flash_op(SLOT_OFFSET(slot), false);
}

/* --- Directory ------------------------------------------------------------ */

bool storage_read_dir(storage_dir_t *out) {
    if (!region_usable) {
        return false;
    }

    storage_dir_t dir;
    memcpy(&dir, flash_at(DIR_OFFSET), sizeof(dir));

    if (dir.magic != STORAGE_MAGIC || dir.version != STORAGE_VERSION ||
        dir.size != sizeof(storage_dir_t)) {
        return false;
    }
    if (storage_crc32((const uint8_t *)&dir + STORAGE_DIR_CRC_FROM,
                      sizeof(dir) - STORAGE_DIR_CRC_FROM) != dir.crc) {
        return false;
    }
    if (dir.boot_slot >= STORAGE_SLOTS) {
        return false;
    }

    *out = dir;
    return true;
}

static bool write_dir(storage_dir_t *dir) {
    dir->magic = STORAGE_MAGIC;
    dir->version = STORAGE_VERSION;
    dir->size = (uint16_t)sizeof(*dir);
    dir->slot_count = STORAGE_SLOTS;
    dir->crc = storage_crc32((const uint8_t *)dir + STORAGE_DIR_CRC_FROM,
                             sizeof(*dir) - STORAGE_DIR_CRC_FROM);

    memset(sector_buf, 0xFF, sizeof(sector_buf));
    memcpy(sector_buf, dir, sizeof(*dir));

    if (!run_flash_op(DIR_OFFSET, true)) {
        return false;
    }

    storage_dir_t check;
    return storage_read_dir(&check);
}

/* The directory as it should look on a device that has never had one. Also the
 * base for a read-modify-write when the existing one does not validate: losing
 * the slot names is a cosmetic loss, and refusing to boot over it would not be. */
static void dir_defaults(storage_dir_t *dir) {
    memset(dir, 0, sizeof(*dir));
    dir->boot_slot = 0;
}

static bool dir_load_or_default(storage_dir_t *dir) {
    if (storage_read_dir(dir)) {
        return true;
    }
    dir_defaults(dir);
    return false;
}

bool storage_set_boot_slot(uint8_t slot) {
    if (!slot_valid(slot) || !region_usable) {
        return false;
    }

    storage_dir_t dir;
    if (dir_load_or_default(&dir) && dir.boot_slot == slot) {
        return true; /* already there, and the directory is sound: no erase */
    }

    dir.boot_slot = slot;
    dir.seq++;
    return write_dir(&dir);
}

bool storage_set_name(uint8_t slot, const char *name) {
    if (!slot_valid(slot) || !region_usable) {
        return false;
    }

    storage_dir_t dir;
    (void)dir_load_or_default(&dir);

    /* Truncated, never overrun, and NUL-padded to the full field so the bytes
     * on flash are deterministic. */
    memset(dir.name[slot], 0, STORAGE_NAME_LEN);
    strncpy(dir.name[slot], name, STORAGE_NAME_LEN - 1);
    dir.seq++;
    return write_dir(&dir);
}
