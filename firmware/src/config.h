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
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 'D','E','N','T' little-endian. Identifies a config blob in flash or on the
 * wire before anything trusts a byte of it. */
#define CONFIG_MAGIC 0x544E4544u

/* 2: the binding tables gained a leading mode dimension and the settings block
 * was carved out of `reserved`, which moved every offset after them. Free to do
 * exactly once -- before step 5, nothing has ever been written to flash.
 *
 * 3: macro_step_t grew a second 16-bit argument so a MACRO_DELAY can carry a
 * range rather than one number. The first bump that costs a migration: it
 * invalidates every saved slot and every .detent backup, and every host client
 * has to move with it. That is why the range went in the cell instead of being
 * squeezed into the spare arg8 byte -- if the format has to break, it should
 * break once and land the honest encoding. */
#define CONFIG_VERSION 3

/* Note these are board-derived: a config blob is only meaningful for a board
 * with this geometry. The `size` field is the cheap cross-check. */
#define CONFIG_KEYS (MATRIX_ROWS * MATRIX_COLS)

#define MACRO_SLOTS 16
#define MACRO_STEPS 32

/*
 * Modes are binding layers: every input is looked up as [mode][index], so the
 * same physical key is a hex digit in mode 0 and a note in mode 1. Two, and
 * deliberately not "layers, as many as you like" -- the roadmap calls out
 * general layering as the feature creep to resist. Raising MODE_COUNT is a
 * one-line change plus new table rows, if the board ever wants a third.
 */
#define MODE_COUNT 2
#define MODE_HID  0
#define MODE_MIDI 1

/* --- Actions ------------------------------------------------------------- */

/*
 * What one input does. Values are wire format: never renumber, only append.
 */
enum action_type {
    ACTION_NONE = 0,
    ACTION_KEY = 1,       /* arg8 = modifiers, arg16 = HID keycode; held while down */
    ACTION_CONSUMER = 2,  /* arg16 = consumer usage; tapped on the down edge */
    ACTION_MACRO = 3,     /* arg8 = macro slot; fired on the down edge */

    /* arg8 = velocity (0 = the config's midi_velocity), arg16 = note 0..127.
     * Held: Note On down, Note Off up. On a detent, On and Off back to back --
     * a detent has no release edge. */
    ACTION_MIDI_NOTE = 4,

    /* arg8 = CC number 0..127. Held: sends arg16 on press and 0 on release,
     * which is what a sustain pedal or any momentary switch wants. On a detent,
     * arg16 is instead the step size (0 = 1) and the direction comes from which
     * table the cell sits in, so a step is never signed and an inverted encoder
     * is a swap of the two cells. See midi_cc_relative for what a step turns
     * into on the wire. */
    ACTION_MIDI_CC = 5,

    /* arg8 = target mode, or MODE_CYCLE. Down edge only, latching. The high bit
     * of arg8 is left free for a momentary (hold-to-switch) variant. */
    ACTION_MODE = 6,

    /* arg8 = target profile slot, or SLOT_NEXT / SLOT_PREV. Down edge only,
     * latching. Loads the slot into the active config; the boot slot is left
     * alone, so a power cycle still comes back where the directory says.
     *
     * Deliberately a load and never a `use`: pointing the boot slot at
     * something erases the directory sector, which is ~50 ms with interrupts
     * off, and this action fires with a key physically held by definition. */
    ACTION_SLOT = 7,
};

/* ACTION_MODE arg8: advance to the next mode instead of naming one. */
#define MODE_CYCLE 0xFFu

/*
 * ACTION_SLOT arg8: step to the adjacent slot instead of naming one, skipping
 * the ones that hold nothing loadable. Both sit above any real slot, the way
 * MODE_CYCLE sits above any real mode.
 *
 * SLOT_NEXT shares the value of CONFIG_SLOT_NONE below, which is a coincidence
 * of two unrelated namespaces -- this is an arg8, that is an active_slot field
 * value -- and not something to write ACT_SLOT(config_slot()) against.
 */
#define SLOT_NEXT 0xFFu
#define SLOT_PREV 0xFEu

typedef struct {
    uint8_t type;   /* enum action_type */
    uint8_t arg8;   /* modifiers, or macro slot */
    uint16_t arg16; /* HID keycode, or consumer usage */
} action_t;

/* --- Macro steps --------------------------------------------------------- */

/*
 * One step of a macro. A tagged cell like action_t, but two bytes wider: only
 * a step needs to carry two 16-bit numbers at once, and widening action_t to
 * match would cost 88 bytes to say nothing.
 *
 * MACRO_END is 0 so that a zeroed slot is a valid empty macro -- which is what
 * erased flash reads as.
 */
enum macro_op {
    MACRO_END = 0,
    MACRO_PRESS = 1,    /* arg8 = modifiers to add, arg16 = keycode (0 = mods only) */
    MACRO_RELEASE = 2,  /* same args, removed instead */
    MACRO_TAP = 3,      /* press then release; costs two USB reports */
    MACRO_DELAY = 4,    /* arg16 = milliseconds; with arg16b, a random range */
    MACRO_CONSUMER = 5, /* arg16 = consumer usage, tapped */
};

typedef struct {
    uint8_t op;     /* enum macro_op */
    uint8_t arg8;   /* modifiers */
    uint16_t arg16; /* keycode, delay ms, or consumer usage */
    /*
     * MACRO_DELAY only, and 0 everywhere else -- config_validate() enforces
     * both. Non-zero makes the wait a uniform random draw from
     * [arg16, arg16b], re-rolled every time the step plays, which is what
     * makes a macro's timing look human. 0 is an exact wait, so every macro
     * written before this field existed means what it always meant.
     */
    uint16_t arg16b;
} macro_step_t;

/* --- The struct ---------------------------------------------------------- */

typedef struct {
    uint32_t magic;   /* CONFIG_MAGIC */
    uint16_t version; /* CONFIG_VERSION */
    uint16_t size;    /* sizeof(detent_config_t), so a host can reject a mismatch */

    /* All four indexed [mode][input]; keys by row * MATRIX_COLS + col. */
    action_t key[MODE_COUNT][CONFIG_KEYS];
    action_t enc_cw[MODE_COUNT][ENC_COUNT]; /* one detent clockwise */
    action_t enc_ccw[MODE_COUNT][ENC_COUNT];
    action_t enc_sw[MODE_COUNT][ENC_COUNT]; /* the shaft push switch, held like a key */

    /* Device-wide settings, carved out of what was `reserved`. Kept byte-sized
     * and in one block so appending the next one costs no alignment padding. */
    uint8_t default_mode;     /* mode at boot */
    uint8_t midi_channel;     /* 0..15. Device-wide rather than per-action: it
                               * keeps action_t at 4 bytes, and nothing here
                               * wants two channels at once yet. */
    uint8_t midi_velocity;    /* used when an action's own velocity is 0 */
    uint8_t midi_cc_relative; /* 0 = absolute: the firmware keeps a 0..127 value
                               * per CC and a detent steps it, which every DAW
                               * understands with no setup. 1 = relative binary
                               * offset (0x41 = +1, 0x3F = -1), keeping no value
                               * at all -- what an endless knob wants in a DAW
                               * that can be told to expect that flavor. */
    uint8_t reserved[28];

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
#define ACT_MODE(m)         { .type = ACTION_MODE, .arg8 = (m) }
#define ACT_SLOT(s)         { .type = ACTION_SLOT, .arg8 = (s) }
#define ACT_NOTE(note)      { .type = ACTION_MIDI_NOTE, .arg16 = (note) }
#define ACT_NOTE_VEL(v, note) \
    { .type = ACTION_MIDI_NOTE, .arg8 = (v), .arg16 = (note) }
#define ACT_CC(cc, val)     { .type = ACTION_MIDI_CC, .arg8 = (cc), .arg16 = (val) }

#define MS_END               { .op = MACRO_END }
#define MS_PRESS(mod, kc)    { .op = MACRO_PRESS, .arg8 = (mod), .arg16 = (kc) }
#define MS_RELEASE(mod, kc)  { .op = MACRO_RELEASE, .arg8 = (mod), .arg16 = (kc) }
#define MS_TAP(kc)           { .op = MACRO_TAP, .arg16 = (kc) }
#define MS_TAP_MOD(mod, kc)  { .op = MACRO_TAP, .arg8 = (mod), .arg16 = (kc) }
#define MS_DELAY(ms)         { .op = MACRO_DELAY, .arg16 = (ms) }
#define MS_DELAY_RAND(lo, hi) \
    { .op = MACRO_DELAY, .arg16 = (lo), .arg16b = (hi) }
#define MS_CONSUMER(usage)   { .op = MACRO_CONSUMER, .arg16 = (usage) }

/* --- API ----------------------------------------------------------------- */

/* Bring up storage and load the boot slot, falling back to the compiled
 * defaults when flash holds nothing this firmware can use. Call before
 * actions_init(): this is the only entry point that may run before the rest of
 * the firmware exists, so it deliberately does not notify anyone. */
void config_init(void);

/* The live config. Every behavioral decision in the firmware reads through
 * this pointer, so step 6 only has to write into what it returns. */
const detent_config_t *config_active(void);

/* --- Mutation ------------------------------------------------------------- */

/*
 * The one write handle: the console's editors today, the host protocol in step
 * 6. Every edit must be followed by config_changed() before the next main-loop
 * iteration, because actions.c holds state that the old config justified --
 * latched bindings, a running macro's step pointer, sounding MIDI notes.
 */
detent_config_t *config_mutable(void);

/* Re-stamp the header and tell actions.c to drop everything the outgoing
 * config was holding. Idempotent, and cheap enough to call after a one-byte
 * edit. */
void config_changed(void);

/* Reload the compiled defaults into the active copy. RAM only -- flash is
 * untouched, so a power cycle brings the saved config back. */
void config_defaults(void);

/* --- Profile slots -------------------------------------------------------- */

/* Persist the active config to a slot. False if the slot is out of range or
 * the write did not read back clean. */
bool config_save(uint8_t slot);

/* Load a slot and apply it. The active config is left alone on failure, so a
 * `load` of an empty slot is a no-op rather than a wipe. */
bool config_load(uint8_t slot);

/* Load a slot and make it the one that boots. Refuses if the slot does not
 * hold a valid config -- pointing the boot slot at nothing would silently
 * demote the device to compiled defaults on the next power cycle. */
bool config_use(uint8_t slot);

/* Load the next (dir > 0) or previous (dir < 0) slot that holds something this
 * firmware can use, wrapping, and skipping the ones that do not. False when
 * there is nothing else to go to -- which includes the case where the only
 * loadable slot is the one already active, because reloading identical bytes
 * would still release every held key for no change at all.
 *
 * From the compiled defaults there is no current slot, so the search starts at
 * slot 0 going up and at the top slot going down. */
bool config_step_slot(int dir);

/* Which slot the active config came from, or CONFIG_SLOT_NONE when it came
 * from the compiled defaults. */
uint8_t config_slot(void);

#define CONFIG_SLOT_NONE 0xFFu

/* --- Validation ----------------------------------------------------------- */

/*
 * Why a config was rejected. Wire format -- the host protocol hands this back
 * so a configurator can point at the cell it got wrong: never renumber.
 */
enum config_fault_code {
    CONFIG_FAULT_NONE = 0,
    CONFIG_FAULT_HEADER = 1,      /* magic, version or size */
    CONFIG_FAULT_ACTION_TYPE = 2, /* not a value of enum action_type */
    CONFIG_FAULT_ACTION_ARG = 3,  /* out of range for that action type */
    CONFIG_FAULT_MACRO_OP = 4,
    CONFIG_FAULT_MACRO_ARG = 5,
    CONFIG_FAULT_SETTING = 6,  /* the device-wide settings block */
    CONFIG_FAULT_RESERVED = 7, /* a reserved byte is not zero */
};

typedef struct {
    uint16_t code;   /* enum config_fault_code */
    uint16_t offset; /* byte offset of the offending field within the config */
} config_fault_t;

/*
 * The semantic layer storage.c deliberately does not have: it validates the
 * container (magic, size, CRC) and stops, so a config can be intact and still
 * be nonsense. `fault` may be NULL; it names the first problem found.
 *
 * Rejects rather than sanitizes -- see config.c for why that is the right way
 * around for something a host wrote.
 */
bool config_validate(const detent_config_t *cfg, config_fault_t *fault);

/* A MACRO_DELAY longer than this is refused, at either end of a range. Not a
 * safety limit -- the player treats a delay as a deadline, not a sleep, and a
 * macro is abortable -- but a host typo turning a key into a 65-second no-op is
 * indistinguishable from a broken board, and no human-scale macro waits ten
 * seconds. */
#define CONFIG_MACRO_DELAY_MAX_MS 10000u

/* --- Layout guarantees ---------------------------------------------------- */

/*
 * These are the actual test for this file. A struct change that silently moves
 * a field would corrupt a flash image or a wire packet at runtime; here it
 * fails the build instead.
 */
static_assert(sizeof(action_t) == 4, "action_t is a 4-byte wire cell");
static_assert(sizeof(macro_step_t) == 6, "macro_step_t is a 6-byte wire cell");
static_assert(sizeof(config_fault_t) == 4, "config_fault_t is a wire cell");

static_assert(offsetof(detent_config_t, magic) == 0, "magic must come first");
static_assert(offsetof(detent_config_t, version) == 4, "version offset is wire format");
static_assert(offsetof(detent_config_t, size) == 6, "size offset is wire format");
static_assert(offsetof(detent_config_t, key) == 8, "key table offset is wire format");
static_assert(offsetof(detent_config_t, default_mode) == 184, "settings offset is wire format");
static_assert(offsetof(detent_config_t, macro) == 216, "macro pool offset is wire format");
static_assert(sizeof(detent_config_t) == 3288, "config layout changed -- bump CONFIG_VERSION");
static_assert(sizeof(detent_config_t) < 4096, "config must fit one flash sector (step 5)");

/* matrix_state() is a uint16_t bitmap, and hid.c indexes its live layer by the
 * same key index. */
static_assert(CONFIG_KEYS <= 16, "key index must fit the matrix_state() bitmap");
static_assert(MACRO_SLOTS <= 255, "macro slot is stored in action_t.arg8");

#endif /* DETENT_CONFIG_H */
