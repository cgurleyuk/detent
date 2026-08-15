/*
 * The config: everything the firmware does, as one plain serializable struct.
 *
 * From here on, device behavior is a pure function of this data. It is
 * compile-time initialized today (src/config.c), but the layout is chosen for
 * the two things it becomes later: the flash image (roadmap step 5) and the
 * payload of the host config protocol (step 6). That is why this header is
 * deliberately free of SDK and TinyUSB includes -- it describes bytes, not
 * behavior, and a host tool must be able to compile it as-is.
 *
 * Layout rules, all enforced by static_assert at the bottom:
 *   - POD only: no pointers, no bitfields, no enum-typed members (an enum's
 *     underlying type is implementation-defined), no variable-length anything.
 *   - Naturally aligned throughout, so there is no implicit padding to reason
 *     about. Deliberately NOT __attribute__((packed)): on Cortex-M0+ a packed
 *     member compiles to byte-wise access, and its address is not safely
 *     takeable -- both bad properties for something a DMA-less flash write and
 *     a memcpy-based protocol will hand around.
 *   - Little-endian. RP2040 is LE and so is every host this will ever talk to;
 *     the protocol inherits the assumption rather than byte-swapping.
 *   - Total size stays under 4096 bytes, one RP2040 flash sector, so step 5 is
 *     a single erase + program with room left for its header and CRC.
 *
 * Growing it later: append fields into `reserved` (which is zeroed, so old
 * images read as "feature off") and leave every existing offset alone. Bump
 * CONFIG_VERSION only when an existing field changes meaning.
 */

#ifndef DETENT_CONFIG_H
#define DETENT_CONFIG_H

#include "board_pins.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

/* 'D','E','N','T' little-endian. Identifies a config blob in flash or on the
 * wire before anything trusts a byte of it. */
#define CONFIG_MAGIC 0x544E4544u

#define CONFIG_VERSION 1

/* Note these are board-derived: a config blob is only meaningful for a board
 * with this geometry. The `size` field is the cheap cross-check. */
#define CONFIG_KEYS (MATRIX_ROWS * MATRIX_COLS)

#define MACRO_SLOTS 16
#define MACRO_STEPS 32

/* --- Actions ------------------------------------------------------------- */

/*
 * What one input does. Values are wire format: never renumber, only append.
 *
 * MIDI and mode switching are reserved here but not implemented -- roadmap
 * step 4 fills them in, and reserving the numbers now means it does not have
 * to renumber anything a host may already have stored.
 */
enum action_type {
    ACTION_NONE = 0,
    ACTION_KEY = 1,       /* arg8 = modifiers, arg16 = HID keycode; held while down */
    ACTION_CONSUMER = 2,  /* arg16 = consumer usage; tapped on the down edge */
    ACTION_MACRO = 3,     /* arg8 = macro slot; fired on the down edge */

    ACTION_MIDI_NOTE = 4, /* reserved, step 4 */
    ACTION_MIDI_CC = 5,   /* reserved, step 4 */
    ACTION_MODE = 6,      /* reserved, step 4 */
};

typedef struct {
    uint8_t type;   /* enum action_type */
    uint8_t arg8;   /* modifiers, or macro slot */
    uint16_t arg16; /* HID keycode, or consumer usage */
} action_t;

/* --- Macro steps --------------------------------------------------------- */

/*
 * One step of a macro. Same shape as action_t on purpose: a host editor can
 * treat both as a 4-byte tagged cell.
 *
 * MACRO_END is 0 so that a zeroed slot is a valid empty macro -- which is what
 * erased flash reads as.
 */
enum macro_op {
    MACRO_END = 0,
    MACRO_PRESS = 1,    /* arg8 = modifiers to add, arg16 = keycode (0 = mods only) */
    MACRO_RELEASE = 2,  /* same args, removed instead */
    MACRO_TAP = 3,      /* press then release; costs two USB reports */
    MACRO_DELAY = 4,    /* arg16 = milliseconds */
    MACRO_CONSUMER = 5, /* arg16 = consumer usage, tapped */
};

typedef struct {
    uint8_t op;     /* enum macro_op */
    uint8_t arg8;   /* modifiers */
    uint16_t arg16; /* keycode, delay ms, or consumer usage */
} macro_step_t;

/* --- The struct ---------------------------------------------------------- */

typedef struct {
    uint32_t magic;   /* CONFIG_MAGIC */
    uint16_t version; /* CONFIG_VERSION */
    uint16_t size;    /* sizeof(detent_config_t), so a host can reject a mismatch */

    action_t key[CONFIG_KEYS];  /* indexed row * MATRIX_COLS + col */
    action_t enc_cw[ENC_COUNT]; /* one detent clockwise */
    action_t enc_ccw[ENC_COUNT];
    action_t enc_sw[ENC_COUNT]; /* the shaft push switch, held like a key */

    /* Zeroed. Future device-wide settings (MIDI channel, active mode, ...)
     * come out of here without moving the macro pool. */
    uint8_t reserved[32];

    /* Fixed slots rather than a packed pool with (offset, length) refs: it
     * wastes a little flash on short macros and buys three things worth more
     * than that -- a host editor writes a slot in place with no compaction, the
     * protocol payload is fixed-length, and the whole config still fits one
     * flash sector. */
    macro_step_t macro[MACRO_SLOTS][MACRO_STEPS];
} detent_config_t;

/* --- Table-authoring sugar ----------------------------------------------- */

#define ACT_NONE            { .type = ACTION_NONE }
#define ACT_KEY(mod, kc)    { .type = ACTION_KEY, .arg8 = (mod), .arg16 = (kc) }
#define ACT_CONSUMER(usage) { .type = ACTION_CONSUMER, .arg16 = (usage) }
#define ACT_MACRO(slot)     { .type = ACTION_MACRO, .arg8 = (slot) }

#define MS_END               { .op = MACRO_END }
#define MS_PRESS(mod, kc)    { .op = MACRO_PRESS, .arg8 = (mod), .arg16 = (kc) }
#define MS_RELEASE(mod, kc)  { .op = MACRO_RELEASE, .arg8 = (mod), .arg16 = (kc) }
#define MS_TAP(kc)           { .op = MACRO_TAP, .arg16 = (kc) }
#define MS_TAP_MOD(mod, kc)  { .op = MACRO_TAP, .arg8 = (mod), .arg16 = (kc) }
#define MS_DELAY(ms)         { .op = MACRO_DELAY, .arg16 = (ms) }
#define MS_CONSUMER(usage)   { .op = MACRO_CONSUMER, .arg16 = (usage) }

/* --- API ----------------------------------------------------------------- */

/* Load the compiled defaults into the active copy. Step 5 makes this try
 * flash first and fall back here; nothing else changes. */
void config_init(void);

/* The live config. Every behavioral decision in the firmware reads through
 * this pointer, so step 6 only has to write into what it returns. */
const detent_config_t *config_active(void);

/* --- Layout guarantees ---------------------------------------------------- */

/*
 * These are the actual test for this file. A struct change that silently moves
 * a field would corrupt a flash image or a wire packet at runtime; here it
 * fails the build instead.
 */
static_assert(sizeof(action_t) == 4, "action_t is a 4-byte wire cell");
static_assert(sizeof(macro_step_t) == 4, "macro_step_t is a 4-byte wire cell");

static_assert(offsetof(detent_config_t, magic) == 0, "magic must come first");
static_assert(offsetof(detent_config_t, version) == 4, "version offset is wire format");
static_assert(offsetof(detent_config_t, size) == 6, "size offset is wire format");
static_assert(offsetof(detent_config_t, key) == 8, "key table offset is wire format");
static_assert(offsetof(detent_config_t, macro) == 128, "macro pool offset is wire format");
static_assert(sizeof(detent_config_t) == 2176, "config layout changed -- bump CONFIG_VERSION");
static_assert(sizeof(detent_config_t) < 4096, "config must fit one flash sector (step 5)");

/* matrix_state() is a uint16_t bitmap, and hid.c indexes its live layer by the
 * same key index. */
static_assert(CONFIG_KEYS <= 16, "key index must fit the matrix_state() bitmap");
static_assert(MACRO_SLOTS <= 255, "macro slot is stored in action_t.arg8");

#endif /* DETENT_CONFIG_H */
