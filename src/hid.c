#include "hid.h"

#include "board_pins.h"
#include "encoder.h"
#include "matrix.h"
#include "usb_descriptors.h"

#include "hardware/sync.h"
#include "tusb.h"

#define MATRIX_KEYS (MATRIX_ROWS * MATRIX_COLS)

/*
 * Bring-up keymap, key index (row * MATRIX_COLS + col) -> HID usage: plain hex
 * digits '0'..'f'. Deliberately boring; roadmap step 3 replaces this with the
 * config-as-data table. Named constants, not arithmetic: HID encodes digits as
 * 1..9,0 (0x1E..0x27), so HID_KEY_0 does not sit before HID_KEY_1.
 */
static const uint8_t keymap[MATRIX_KEYS] = {
    HID_KEY_0, HID_KEY_1, HID_KEY_2, HID_KEY_3,
    HID_KEY_4, HID_KEY_5, HID_KEY_6, HID_KEY_7,
    HID_KEY_8, HID_KEY_9, HID_KEY_A, HID_KEY_B,
    HID_KEY_C, HID_KEY_D, HID_KEY_E, HID_KEY_F,
};

/*
 * Cap on queued volume ticks. With the host stalled (suspended, endpoint
 * busy), an unbounded backlog would keep changing the volume long after the
 * knob stopped; 8 ticks is ~16 ms of catch-up at two reports per tick.
 */
#define VOLUME_PENDING_MAX 8

static uint16_t sent_keys;     /* matrix bitmap in the last accepted report */
static int32_t last_pos[ENC_COUNT];
static int32_t volume_pending; /* signed detents not yet sent, CW positive */
static bool consumer_held;     /* last consumer report was a usage: owe a release */

/*
 * Every TinyUSB call from the main loop goes through here with interrupts
 * masked. pico_stdio_usb services tud_task() from a low-priority IRQ, and its
 * guard mutex is static in stdio_usb.c -- unreachable for us. Both this send
 * path and the CDC driver inside tud_task() lock TinyUSB's _usbd_mutex, so if
 * that IRQ preempts us mid-claim it blocks forever on a mutex owned by the
 * thread it interrupted. Masking IRQs for the few microseconds of the claim
 * plus a <=16-byte copy closes the window. (tud_hid_report_complete_cb is not
 * an alternative for pacing: it runs in that same IRQ context.)
 */
static bool hid_send(uint8_t report_id, const void *report, uint16_t len) {
    uint32_t save = save_and_disable_interrupts();
    bool ok = tud_hid_ready() && tud_hid_report(report_id, report, len);
    restore_interrupts(save);
    return ok;
}

static void send_keyboard(uint16_t keys) {
    hid_keyboard_report_t r = { .modifier = 0, .reserved = 0, .keycode = { 0 } };

    /* 6KRO: the first six pressed keys by index win; a 7th is silently
     * dropped until something releases. Fine for a macro pad. */
    uint n = 0;
    for (uint i = 0; i < MATRIX_KEYS && n < 6; i++) {
        if (keys & (1u << i)) {
            r.keycode[n++] = keymap[i];
        }
    }

    if (hid_send(USBD_REPORT_ID_KEYBOARD, &r, sizeof(r))) {
        sent_keys = keys;
    }
}

void hid_init(void) {
    sent_keys = 0;
    volume_pending = 0;
    consumer_held = false;
    for (uint i = 0; i < ENC_COUNT; i++) {
        last_pos[i] = encoder_position((uint8_t)i);
    }
}

void hid_task(void) {
    /*
     * Fold encoder movement into pending volume ticks. Both encoders do
     * volume for now: this stage exists to prove the send path, and a silent
     * second encoder would be HID-invisible. Positions are absolute, so no
     * movement is lost while the endpoint is busy -- only the clamp forgets.
     */
    for (uint i = 0; i < ENC_COUNT; i++) {
        int32_t pos = encoder_position((uint8_t)i);
        volume_pending += pos - last_pos[i];
        last_pos[i] = pos;
    }
    if (volume_pending > VOLUME_PENDING_MAX) {
        volume_pending = VOLUME_PENDING_MAX;
    }
    if (volume_pending < -VOLUME_PENDING_MAX) {
        volume_pending = -VOLUME_PENDING_MAX;
    }

    /* Cheap pre-check; the authoritative one is inside hid_send. Covers
     * unmounted, suspended, and report-in-flight -- which also paces this
     * task to the endpoint's 1 ms bInterval with no timer of ours. */
    if (!tud_hid_ready()) {
        return;
    }

    /* One report per call, keyboard first: a delayed keystroke is felt, a
     * volume tick delayed by a millisecond is not. Diffing against the last
     * *accepted* report makes a failed send retry next call, and a bus reset
     * mid-hold self-heal on the next state change. */
    uint16_t keys = matrix_state();
    if (keys != sent_keys) {
        send_keyboard(keys);
        return;
    }

    /* Consumer usages are one-shot: a detent is a usage report followed by an
     * empty (0x0000) release report, hence two reports per tick. */
    if (consumer_held) {
        uint16_t release = 0;
        if (hid_send(USBD_REPORT_ID_CONSUMER, &release, sizeof(release))) {
            consumer_held = false;
        }
        return;
    }
    if (volume_pending != 0) {
        uint16_t usage = (volume_pending > 0) ? HID_USAGE_CONSUMER_VOLUME_INCREMENT
                                              : HID_USAGE_CONSUMER_VOLUME_DECREMENT;
        if (hid_send(USBD_REPORT_ID_CONSUMER, &usage, sizeof(usage))) {
            volume_pending += (volume_pending > 0) ? -1 : 1;
            consumer_held = true;
        }
    }
}
