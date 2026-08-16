/*
 * detent -- 4x4 macro keypad + 2 rotary encoders on an RP2040.
 *
 * This build is a composite USB device: the CDC console reports every input
 * event, edits and saves the config, and can reset the board, while the HID and
 * MIDI interfaces act out whatever the config says -- keycodes, consumer
 * usages, macros, notes and CCs. Behavior is a pure function of that config,
 * which is loaded from one of four flash profile slots at boot (src/storage.c)
 * and falls back to the compiled defaults (src/config.c). A second HID
 * interface carries the host config protocol (src/proto.c), so the same config
 * is editable from a program without reflashing.
 *
 * Structure is deliberately boring: one core, one loop, two rate gates, no
 * interrupts and no timers. Scanning stays on the main loop so that printing --
 * which can block for up to 500 ms when a connected host stops draining the CDC
 * port -- is never attempted from interrupt context.
 */

#include "actions.h"
#include "board_pins.h"
#include "config.h"
#include "console.h"
#include "encoder.h"
#include "hid.h"
#include "matrix.h"
#include "midi.h"
#include "proto.h"
#include "rawhid.h"

#include "pico/stdlib.h"

/*
 * Returns true when *deadline has passed, and advances it by period_us.
 *
 * The catch-up guard matters: console_task() can stall the loop for a few
 * hundred milliseconds, and without it the next call would fire hundreds of
 * back-to-back scans trying to catch up on a schedule that no longer means
 * anything. Slipping the deadline forward is the right call for polling.
 */
static bool due(absolute_time_t *deadline, uint32_t period_us) {
    absolute_time_t now = get_absolute_time();
    if (absolute_time_diff_us(now, *deadline) > 0) {
        return false;
    }

    *deadline = delayed_by_us(*deadline, period_us);
    if (absolute_time_diff_us(now, *deadline) <= 0) {
        *deadline = delayed_by_us(now, period_us);
    }
    return true;
}

int main(void) {
    stdio_init_all();

    /* Config first: actions_init() seeds its edge state from the scanners, and
     * everything downstream reads config_active(). */
    config_init();

    matrix_init();
    encoder_init();
    console_init();
    hid_init();
    midi_init();
    rawhid_init();
    proto_init();
    actions_init();

    absolute_time_t next_encoder = make_timeout_time_us(ENCODER_POLL_PERIOD_US);
    absolute_time_t next_matrix = make_timeout_time_us(MATRIX_SCAN_PERIOD_US);

    while (true) {
        if (due(&next_encoder, ENCODER_POLL_PERIOD_US)) {
            encoder_poll();
        }
        if (due(&next_matrix, MATRIX_SCAN_PERIOD_US)) {
            matrix_scan();
        }
        /* All before console_task(): keystrokes leave before the console gets
         * a chance to stall the loop on a stuffed CDC port. actions_task()
         * turns input edges into HID and MIDI intent and steps the macro
         * player; hid_task() and midi_task() are the transports that each get
         * one message onto the wire. proto_task() handles at most one host
         * request -- after the two transports, because a keystroke matters more
         * than a config frame, and before the console, because a SAVE it
         * services stalls for ~50 ms and the console is the designated stall. */
        actions_task();
        hid_task();
        midi_task();
        proto_task();
        console_task();
    }
}
