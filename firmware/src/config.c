/*
 * The default config -- the one table you edit to change what this board does --
 * plus the policy around the active copy: where it comes from at boot, and what
 * has to happen when something rewrites it.
 *
 * Nothing here executes behavior; actions.c reads the active copy and turns it
 * into HID intent. The flash layer under this file (storage.c) knows nothing
 * about what a config means, and everything above it knows nothing about flash.
 */

#include "config.h"

#include "actions.h"
#include "storage.h"

#include "tusb.h"

#include <string.h>

/*
 * Mode 0 (HID): keys r0c0..r3c2 stay on hex digits '0'..'e'.
 *
 * That is not nostalgia for the bring-up firmware: the hardware checklist in
 * ai/tasks.md is still open, and "key rXcY types digit (row*4+col)" is the test
 * that finds a swapped row or a ghosting diode. Retire it once the matrix is
 * trusted.
 *
 * r3c3 is the odd one out and cycles the mode, in *both* layers. It has to be a
 * key: enc1's shaft switch used to be the toggle, and on a board with no shaft
 * switches (BOARD_HAS_ENC_SW) that would leave the console's `m` and a host
 * config write as the only ways out of the MIDI layer -- a keypad you cannot
 * get back to typing on without a terminal. Same cell in both layers so the
 * toggle does not move under your finger.
 *
 * It costs the macro its default binding: macro 0 still exists in the pool and
 * `bind 0 rNcN macro 0` still reaches it, but nothing fires it out of the box.
 * A mode you cannot leave is worse than a demo you have to ask for.
 *
 * Mode 1 (MIDI) plays a chromatic run from C3, and the encoders drive two CCs.
 * Chromatic rather than a scale because it is a test before it is an
 * instrument: every key should be one semitone above the last, so a wrong note
 * is audible rather than merely tasteless. It stops at note 62 rather than 63,
 * because r3c3 is the way back.
 */
static const detent_config_t default_config = {
    .magic = CONFIG_MAGIC,
    .version = CONFIG_VERSION,
    .size = sizeof(detent_config_t),

    .default_mode = MODE_HID,
    .midi_channel = 0,     /* channel 1 as a DAW displays it */
    .midi_velocity = 100,  /* no pressure sensing, so one fixed velocity */
    .midi_cc_relative = 0, /* absolute: works in any DAW without setup */

    .key = {
        /* Named constants, not arithmetic: HID orders digits 1..9,0
         * (0x1E..0x27), so HID_KEY_0 does not sit before HID_KEY_1. */
        [MODE_HID] = {
            ACT_KEY(0, HID_KEY_0), ACT_KEY(0, HID_KEY_1),
            ACT_KEY(0, HID_KEY_2), ACT_KEY(0, HID_KEY_3),
            ACT_KEY(0, HID_KEY_4), ACT_KEY(0, HID_KEY_5),
            ACT_KEY(0, HID_KEY_6), ACT_KEY(0, HID_KEY_7),
            ACT_KEY(0, HID_KEY_8), ACT_KEY(0, HID_KEY_9),
            ACT_KEY(0, HID_KEY_A), ACT_KEY(0, HID_KEY_B),
            ACT_KEY(0, HID_KEY_C), ACT_KEY(0, HID_KEY_D),
            ACT_KEY(0, HID_KEY_E), ACT_MODE(MODE_CYCLE),
        },
        /* MIDI note 48 is C3 (C2 in the octave numbering some DAWs use --
         * every vendor disagrees, the number on the wire does not). */
        [MODE_MIDI] = {
            ACT_NOTE(48), ACT_NOTE(49), ACT_NOTE(50), ACT_NOTE(51),
            ACT_NOTE(52), ACT_NOTE(53), ACT_NOTE(54), ACT_NOTE(55),
            ACT_NOTE(56), ACT_NOTE(57), ACT_NOTE(58), ACT_NOTE(59),
            ACT_NOTE(60), ACT_NOTE(61), ACT_NOTE(62), ACT_MODE(MODE_CYCLE),
        },
    },

    /*
     * The encoders are finally different from each other, which is the whole
     * point of the config being data: step 2 had both of them hardwired to
     * volume because the keymap lived in the report builder.
     */
    .enc_cw = {
        [MODE_HID] = {
            ACT_CONSUMER(HID_USAGE_CONSUMER_VOLUME_INCREMENT),
            ACT_CONSUMER(HID_USAGE_CONSUMER_SCAN_NEXT),
        },
        /* CC 16 and 17: the General Purpose controllers, which no standard
         * mapping claims, so nothing in a DAW is already listening to them. The
         * step is 1 in both directions. */
        [MODE_MIDI] = { ACT_CC(16, 1), ACT_CC(17, 1) },
    },
    .enc_ccw = {
        [MODE_HID] = {
            ACT_CONSUMER(HID_USAGE_CONSUMER_VOLUME_DECREMENT),
            ACT_CONSUMER(HID_USAGE_CONSUMER_SCAN_PREVIOUS),
        },
        [MODE_MIDI] = { ACT_CC(16, 1), ACT_CC(17, 1) },
    },
    /*
     * The shaft switches are not populated on rev A: switchless encoders in the
     * EC11 footprint, and the switch pads are not routed anywhere. So these
     * cells are unbound -- not because the bytes went away (they did not, and
     * see board_pins.h for why deleting them would cost a format migration for
     * a feature the next board probably wants) but because a default that
     * pretends there is hardware to press is a lie in every dump.
     *
     * What was here on the assumption they existed: mute and MODE_CYCLE in
     * HID, sustain (CC 64, held, 127 down / 0 up) and MODE_CYCLE in MIDI. Put
     * it back verbatim on a board that defines BOARD_HAS_ENC_SW -- and move the
     * mode toggle off r3c3 then, or leave it in both places.
     */
    .enc_sw = {
        [MODE_HID] = { ACT_NONE, ACT_NONE },
        [MODE_MIDI] = { ACT_NONE, ACT_NONE },
    },

    .macro = {
        /* 0: types "detent" and Enter. Visible in any text field, and the
         * repeated 't' proves each step really reaches the host rather than
         * being coalesced away by the report diff. */
        {
            MS_TAP(HID_KEY_D), MS_TAP(HID_KEY_E), MS_TAP(HID_KEY_T),
            MS_TAP(HID_KEY_E), MS_TAP(HID_KEY_N), MS_TAP(HID_KEY_T),
            MS_TAP(HID_KEY_ENTER),
            MS_END,
        },
        /* 1: Ctrl+Shift+Esc. Unbound, and here to exercise the other step
         * shape: modifiers held across a tap. Sent as press / tap / release
         * rather than one modified tap, because some hosts want the modifier
         * to land in a report before the key does. */
        {
            MS_PRESS(KEYBOARD_MODIFIER_LEFTCTRL | KEYBOARD_MODIFIER_LEFTSHIFT, 0),
            MS_TAP(HID_KEY_ESCAPE),
            MS_RELEASE(KEYBOARD_MODIFIER_LEFTCTRL | KEYBOARD_MODIFIER_LEFTSHIFT, 0),
            MS_END,
        },
        /* Slots 2..15 are zeroed, which reads as MACRO_END: empty. */
    },
};

/*
 * The active copy lives in RAM (2.2 KB of 264 KB), and it is the seam the whole
 * roadmap hangs off: flash loads into it at boot, the console's editors write
 * into it, and step 6's host protocol will write into the same buffer. Nothing
 * outside this file may write it, and nothing outside this file knows that
 * flash exists.
 */
static detent_config_t active;

/* Which slot `active` came from, for the console's dump and for a bare `save`
 * with no argument. */
static uint8_t active_slot = CONFIG_SLOT_NONE;

/* The compiled defaults, without notifying anyone. config_init() runs before
 * hid_init() and midi_init(), so it must not reach into actions.c. */
static void load_defaults(void) {
    memcpy(&active, &default_config, sizeof(active));
    active_slot = CONFIG_SLOT_NONE;
}

void config_init(void) {
    storage_init();

    /*
     * A device that has never been written to has an erased region, whose first
     * word is 0xFFFFFFFF and so fails the magic check -- the fresh-device path
     * and the corrupt-flash path are deliberately the same path. A bad
     * directory means "boot slot 0" rather than a refusal to boot; losing which
     * profile was selected is recoverable, not booting is not.
     */
    storage_dir_t dir;
    uint8_t boot = storage_read_dir(&dir) ? dir.boot_slot : 0;

    /* Peeked and validated before it is copied: storage.c checks the container,
     * which leaves "intact but nonsense" as a way to boot into a config nothing
     * can act on. A slot that fails either check is treated exactly like an
     * empty one -- the compiled defaults, which always work. */
    const detent_config_t *cfg = storage_slot_peek(boot);
    if (cfg && config_validate(cfg, NULL)) {
        memcpy(&active, cfg, sizeof(active));
        active_slot = boot;
        return;
    }
    load_defaults();
}

const detent_config_t *config_active(void) {
    return &active;
}

/* --- Mutation ------------------------------------------------------------- */

detent_config_t *config_mutable(void) {
    return &active;
}

void config_changed(void) {
    /* The header describes the buffer, not whatever wrote into it: a console
     * edit or a partial protocol write must never leave the active config
     * claiming a version it is not. This is also what makes `save` after any
     * edit produce a well-formed blob. */
    active.magic = CONFIG_MAGIC;
    active.version = CONFIG_VERSION;
    active.size = sizeof(active);

    actions_config_changed();
}

void config_defaults(void) {
    load_defaults();
    config_changed();
}

/* --- Validation ----------------------------------------------------------- */

/*
 * Rejects, never sanitizes. Three reasons, in the order they matter:
 *
 *   - A clamp breaks byte-identical write-then-read, which is the property the
 *     desktop app gets built on. A configurator that cannot trust what it reads
 *     back has to model the firmware's clamping rules to stay in sync, and it
 *     will get them wrong.
 *   - The one entity that can fix a bad config is on the other end of a
 *     synchronous request, right now. Telling it is strictly better than
 *     guessing on its behalf.
 *   - A fault code plus an offset points at the cell that is wrong. A silently
 *     clamped value points at nothing.
 *
 * Note that almost none of this is a memory-safety check -- midi.c clamps its
 * arguments, actions.c ignores an out-of-range macro slot and an unknown action
 * type, and the player ends on an op it does not recognize. This is about
 * refusing a config that would quietly do nothing, or the wrong thing, which is
 * harder to debug from the other side of a USB cable than an error frame.
 */

static bool fault(config_fault_t *out, uint16_t code, size_t offset) {
    if (out) {
        out->code = code;
        out->offset = (uint16_t)offset;
    }
    return false;
}

/* One binding cell. `off` is its offset within the config, for the fault. */
static bool validate_action(const action_t *a, size_t off, config_fault_t *f) {
    switch (a->type) {
    case ACTION_NONE:
        /* arg8 and arg16 are don't-care: a cleared cell is inert whatever
         * else is in it. */
        return true;
    case ACTION_KEY:
        /* The one check here that prevents *wrong* behavior rather than dead
         * behavior: actions.c casts arg16 to uint8_t, so keycode 0x11E would
         * silently become 0x1E and type a different character. arg8 needs no
         * check -- all eight bits are valid HID modifiers. */
        return a->arg16 <= 0xFFu || fault(f, CONFIG_FAULT_ACTION_ARG, off);
    case ACTION_CONSUMER:
        return true; /* any 16-bit usage is legal */
    case ACTION_MACRO:
        return a->arg8 < MACRO_SLOTS || fault(f, CONFIG_FAULT_ACTION_ARG, off);
    case ACTION_MIDI_NOTE:
        return (a->arg16 <= 127u && a->arg8 <= 127u) ||
               fault(f, CONFIG_FAULT_ACTION_ARG, off);
    case ACTION_MIDI_CC:
        /* arg16 is a value when the cell is held and a step size when it is on a
         * detent; 0..127 is the honest bound for both. */
        return (a->arg8 <= 127u && a->arg16 <= 127u) ||
               fault(f, CONFIG_FAULT_ACTION_ARG, off);
    case ACTION_MODE:
        return (a->arg8 < MODE_COUNT || a->arg8 == MODE_CYCLE) ||
               fault(f, CONFIG_FAULT_ACTION_ARG, off);
    case ACTION_SLOT:
        /* Bounded on STORAGE_SLOTS rather than a constant of its own: this file
         * already includes storage.h and already spells the bound that way in
         * config_save() and config_load(). arg16 goes unchecked, like
         * ACTION_MODE's -- nothing reads it, and inventing a stricter rule than
         * the arm this copies would reject cells the firmware acts on fine. */
        return (a->arg8 < STORAGE_SLOTS || a->arg8 == SLOT_NEXT ||
                a->arg8 == SLOT_PREV) ||
               fault(f, CONFIG_FAULT_ACTION_ARG, off);
    default:
        /*
         * Deliberately stricter than actions.c, which tolerates an unknown type
         * on purpose so a flash image written by a newer build degrades to
         * "that key does nothing" instead of misbehaving. Here the writer was
         * just told this firmware's CONFIG_VERSION in the handshake it had to
         * send first, so a type we do not know is its bug, not a time traveler.
         */
        return fault(f, CONFIG_FAULT_ACTION_TYPE, off);
    }
}

static bool validate_step(const macro_step_t *s, size_t off, config_fault_t *f) {
    /*
     * Only MACRO_DELAY reads arg16b, so every other op has to leave it zero --
     * the same argument the dead-space sweep below makes, applied to a field
     * instead of a cell. These two bytes have never held anything, and refusing
     * junk now is what keeps them free for whatever wants them next. Checked
     * per arm rather than up front so that an op we do not know is still
     * reported as an op problem.
     */
    switch (s->op) {
    case MACRO_END:
    case MACRO_CONSUMER:
        return s->arg16b == 0 || fault(f, CONFIG_FAULT_MACRO_ARG, off);
    case MACRO_PRESS:
    case MACRO_RELEASE:
    case MACRO_TAP:
        return (s->arg16 <= 0xFFu && s->arg16b == 0) || /* truncation, as above */
               fault(f, CONFIG_FAULT_MACRO_ARG, off);
    case MACRO_DELAY:
        /*
         * arg16b == 0 is an exact wait; anything else is the top of a random
         * range and must be strictly above the bottom. Strictly, not merely
         * above-or-equal, so a fixed wait has exactly one encoding -- an
         * accepted config stays canonical, which is the property the whole
         * read-edit-write-back round trip is built on.
         */
        return (s->arg16 <= CONFIG_MACRO_DELAY_MAX_MS &&
                (s->arg16b == 0 || (s->arg16b > s->arg16 &&
                                    s->arg16b <= CONFIG_MACRO_DELAY_MAX_MS))) ||
               fault(f, CONFIG_FAULT_MACRO_ARG, off);
    default:
        return fault(f, CONFIG_FAULT_MACRO_OP, off);
    }
}

bool config_validate(const detent_config_t *cfg, config_fault_t *f) {
    if (f) {
        *f = (config_fault_t){ .code = CONFIG_FAULT_NONE };
    }

    if (cfg->magic != CONFIG_MAGIC) {
        return fault(f, CONFIG_FAULT_HEADER, offsetof(detent_config_t, magic));
    }
    if (cfg->version != CONFIG_VERSION) {
        return fault(f, CONFIG_FAULT_HEADER, offsetof(detent_config_t, version));
    }
    if (cfg->size != sizeof(*cfg)) {
        return fault(f, CONFIG_FAULT_HEADER, offsetof(detent_config_t, size));
    }

    for (uint8_t m = 0; m < MODE_COUNT; m++) {
        for (uint8_t i = 0; i < CONFIG_KEYS; i++) {
            if (!validate_action(&cfg->key[m][i],
                                 (size_t)((const uint8_t *)&cfg->key[m][i] -
                                          (const uint8_t *)cfg), f)) {
                return false;
            }
        }
        for (uint8_t i = 0; i < ENC_COUNT; i++) {
            const action_t *enc[] = { &cfg->enc_cw[m][i], &cfg->enc_ccw[m][i],
                                      &cfg->enc_sw[m][i] };
            for (uint8_t k = 0; k < 3; k++) {
                if (!validate_action(enc[k],
                                     (size_t)((const uint8_t *)enc[k] -
                                              (const uint8_t *)cfg), f)) {
                    return false;
                }
            }
        }
    }

    if (cfg->default_mode >= MODE_COUNT) {
        return fault(f, CONFIG_FAULT_SETTING, offsetof(detent_config_t, default_mode));
    }
    if (cfg->midi_channel > 15u) {
        return fault(f, CONFIG_FAULT_SETTING, offsetof(detent_config_t, midi_channel));
    }
    if (cfg->midi_velocity > 127u) {
        return fault(f, CONFIG_FAULT_SETTING, offsetof(detent_config_t, midi_velocity));
    }
    if (cfg->midi_cc_relative > 1u) {
        return fault(f, CONFIG_FAULT_SETTING, offsetof(detent_config_t, midi_cc_relative));
    }

    /*
     * The growth plan in config.h is "append into reserved, which is zeroed, so
     * an old image reads a new field as off". That only holds if nothing ever
     * writes garbage there. Enforcing it now, while no build has ever put a
     * non-zero byte in it, is the one moment this costs nothing.
     */
    for (size_t i = 0; i < sizeof(cfg->reserved); i++) {
        if (cfg->reserved[i] != 0) {
            return fault(f, CONFIG_FAULT_RESERVED,
                         offsetof(detent_config_t, reserved) + i);
        }
    }

    /*
     * Every step, including the tail past MACRO_END, which the player never
     * reaches. Validating it makes an accepted config canonical -- so a host
     * that reads, edits one step and writes back cannot smuggle junk into the
     * dead space, and a future format that gives those bytes a meaning does not
     * inherit a field of garbage. Nothing in the wild fails this: static
     * initialization zeroes the tail, and so does erased flash.
     */
    for (uint8_t s = 0; s < MACRO_SLOTS; s++) {
        for (uint8_t n = 0; n < MACRO_STEPS; n++) {
            if (!validate_step(&cfg->macro[s][n],
                               (size_t)((const uint8_t *)&cfg->macro[s][n] -
                                        (const uint8_t *)cfg), f)) {
                return false;
            }
        }
    }

    return true;
}

/* --- Profile slots -------------------------------------------------------- */

/*
 * Deliberately does not validate. Every path that can write `active` has
 * already done so -- the console's parsers range-check each field, the protocol
 * validates before it applies, and a load validates before it copies -- so a
 * check here could only ever fire on a firmware bug, and turning a firmware bug
 * into a mute "failed" at the console is worse than writing the bytes.
 */
bool config_save(uint8_t slot) {
    if (slot >= STORAGE_SLOTS) {
        return false;
    }
    if (!storage_write_slot(slot, &active)) {
        return false;
    }
    active_slot = slot;
    return true;
}

bool config_load(uint8_t slot) {
    if (slot >= STORAGE_SLOTS) {
        return false;
    }
    /* Both checks happen before a byte is copied, so a rejected slot leaves
     * `active` exactly as it was -- which is what makes a `load` of an empty or
     * corrupt slot a no-op rather than a wipe. */
    const detent_config_t *cfg = storage_slot_peek(slot);
    if (!cfg || !config_validate(cfg, NULL)) {
        return false;
    }
    memcpy(&active, cfg, sizeof(active));
    active_slot = slot;
    config_changed();
    return true;
}

bool config_use(uint8_t slot) {
    if (!config_load(slot)) {
        return false;
    }
    return storage_set_boot_slot(slot);
}

/*
 * Written over config_load() so it inherits every property that has: the peek
 * and the semantic validation happen before a byte is copied, active_slot moves
 * with the copy, and config_changed() tells actions.c to let go of what the
 * outgoing config justified.
 *
 * Empty and corrupt slots are skipped rather than refused. A board with slots 0
 * and 2 written and 1 erased must not dead-end on 1 -- and the two states are
 * already one state everywhere else in this tree, because there is nothing a
 * user would do differently about them.
 */
bool config_step_slot(int dir) {
    if (dir == 0) {
        return false;
    }

    uint8_t from = active_slot;
    /* Going down is going up by STORAGE_SLOTS - 1, which keeps the walk in
     * unsigned arithmetic and off the negative-modulo question entirely. */
    uint8_t step = (dir > 0) ? 1u : (uint8_t)(STORAGE_SLOTS - 1u);
    uint8_t s = (from == CONFIG_SLOT_NONE)
                    ? (uint8_t)((dir > 0) ? 0u : STORAGE_SLOTS - 1u)
                    : (uint8_t)((from + step) % STORAGE_SLOTS);

    for (uint8_t n = 0; n < STORAGE_SLOTS; n++) {
        /* The `s != from` guard is what makes a board with one loadable slot a
         * no-op instead of a reload: the bytes would be identical, but the
         * reload still drops every held key and every sounding note. When
         * `from` is CONFIG_SLOT_NONE it matches nothing, so a device on the
         * compiled defaults considers all four. */
        if (s != from && config_load(s)) {
            return true;
        }
        s = (uint8_t)((s + step) % STORAGE_SLOTS);
    }
    return false;
}

uint8_t config_slot(void) {
    return active_slot;
}
