/*
 * The default config -- the one table you edit to change what this board does.
 *
 * Nothing here executes behavior; actions.c reads the active copy and turns it
 * into HID intent. This file is data.
 */

#include "config.h"

#include "tusb.h"

#include <string.h>

/*
 * Mode 0 (HID): keys r0c0..r3c2 stay on hex digits '0'..'e'.
 *
 * That is not nostalgia for the bring-up firmware: the hardware checklist in
 * ai/tasks.md is still open, and "key rXcY types digit (row*4+col)" is the test
 * that finds a swapped row or a ghosting diode. Retire it once the matrix is
 * trusted. r3c3 is the odd one out and fires a macro, because a step that
 * claims macros work should be visible without a config editor.
 *
 * Mode 1 types letters 'a'..'p' -- placeholder bindings that make a layer flip
 * obvious in any text field without MIDI being involved at all.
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
            ACT_KEY(0, HID_KEY_E), ACT_MACRO(0),
        },
        /* Letters are contiguous from HID_KEY_A, so arithmetic is safe here. */
        [MODE_MIDI] = {
            ACT_KEY(0, HID_KEY_A + 0),  ACT_KEY(0, HID_KEY_A + 1),
            ACT_KEY(0, HID_KEY_A + 2),  ACT_KEY(0, HID_KEY_A + 3),
            ACT_KEY(0, HID_KEY_A + 4),  ACT_KEY(0, HID_KEY_A + 5),
            ACT_KEY(0, HID_KEY_A + 6),  ACT_KEY(0, HID_KEY_A + 7),
            ACT_KEY(0, HID_KEY_A + 8),  ACT_KEY(0, HID_KEY_A + 9),
            ACT_KEY(0, HID_KEY_A + 10), ACT_KEY(0, HID_KEY_A + 11),
            ACT_KEY(0, HID_KEY_A + 12), ACT_KEY(0, HID_KEY_A + 13),
            ACT_KEY(0, HID_KEY_A + 14), ACT_KEY(0, HID_KEY_A + 15),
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
        [MODE_MIDI] = { ACT_KEY(0, HID_KEY_ARROW_UP), ACT_KEY(0, HID_KEY_ARROW_RIGHT) },
    },
    .enc_ccw = {
        [MODE_HID] = {
            ACT_CONSUMER(HID_USAGE_CONSUMER_VOLUME_DECREMENT),
            ACT_CONSUMER(HID_USAGE_CONSUMER_SCAN_PREVIOUS),
        },
        [MODE_MIDI] = { ACT_KEY(0, HID_KEY_ARROW_DOWN), ACT_KEY(0, HID_KEY_ARROW_LEFT) },
    },
    /*
     * Whether these switches are even populated is unverified (ai/tasks.md).
     * Binding them is safe either way: encoder.c pulls the pins up and reads
     * them active-low, so an absent switch simply never presses -- and if they
     * do exist, this is the test that says so.
     *
     * enc1's switch is the mode toggle in both modes, so a flip needs no
     * terminal. If those switches turn out not to exist, the console's `m` is
     * the only way to change mode until step 6 makes the config editable.
     */
    .enc_sw = {
        [MODE_HID] = {
            ACT_CONSUMER(HID_USAGE_CONSUMER_MUTE),
            ACT_MODE(MODE_CYCLE),
        },
        [MODE_MIDI] = {
            ACT_CONSUMER(HID_USAGE_CONSUMER_MUTE),
            ACT_MODE(MODE_CYCLE),
        },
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
 * The active copy lives in RAM (2.2 KB of 264 KB) even though nothing writes to
 * it yet. That is the entire seam for what comes next: step 5 has config_init()
 * try flash and fall back to the defaults, step 6 has the host protocol write
 * into this buffer. Neither touches a line outside this file.
 */
static detent_config_t active;

void config_init(void) {
    memcpy(&active, &default_config, sizeof(active));
}

const detent_config_t *config_active(void) {
    return &active;
}
