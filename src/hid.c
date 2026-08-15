#include "hid.h"

#include "board_pins.h"
#include "config.h"
#include "usb_descriptors.h"

#include "hardware/sync.h"
#include "tusb.h"

#include <string.h>

/* One live slot per matrix key, plus one per encoder shaft switch -- the
 * switches are held inputs too, so they go through the same path. */
#define LIVE_SLOTS (CONFIG_KEYS + ENC_COUNT)

/* A 6KRO report cannot hold more than six anyway. */
#define MACRO_KEYS 6

/*
 * Depth of the consumer queue. Each entry costs two reports (usage, then the
 * 0x0000 release), so eight is ~16 ms of catch-up at the 1 ms bInterval. It is
 * the successor to step 2's volume clamp: a stalled host must not bank a tail
 * of volume ticks that keep firing long after the knob stopped. Power of two so
 * the wrap is a mask.
 */
#define CONSUMER_QUEUE 8u
#define CONSUMER_MASK (CONSUMER_QUEUE - 1u)

/* Live layer: keycode and modifiers contributed by each held input. */
static uint8_t live_kc[LIVE_SLOTS];
static uint8_t live_mod[LIVE_SLOTS];

/* Macro layer: what the running macro currently holds down. */
static uint8_t macro_kc[MACRO_KEYS];
static uint8_t macro_mod;

/* The last report the endpoint accepted. Diffing against this (rather than
 * against the previous *attempt*) makes a failed send retry next call and a bus
 * reset mid-hold self-heal on the next state change. */
static hid_keyboard_report_t sent;

static uint16_t consumer_q[CONSUMER_QUEUE];
static uint32_t cq_head, cq_tail;
static uint32_t consumer_dropped;
static bool consumer_held; /* last consumer report was a usage: a release is owed */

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

/*
 * Build the report both layers want right now.
 *
 * Macro keycodes are placed first, then live keys by index. Deliberately not
 * plain index order: six physically held keys would otherwise starve the macro
 * that is mid-flight, and a macro silently losing a keystroke is much harder to
 * explain than a 7th held key doing nothing. Modifiers merge from every source
 * regardless, since they cost no keycode slot.
 */
static void compose(hid_keyboard_report_t *r) {
    memset(r, 0, sizeof(*r));
    r->modifier = macro_mod;

    uint n = 0;
    for (uint i = 0; i < MACRO_KEYS && n < 6; i++) {
        if (macro_kc[i]) {
            r->keycode[n++] = macro_kc[i];
        }
    }
    for (uint i = 0; i < LIVE_SLOTS; i++) {
        r->modifier |= live_mod[i];
        if (!live_kc[i] || n >= 6) {
            continue;
        }
        /* Skip a usage already in the report. Two inputs can legitimately carry
         * the same keycode -- a macro tapping '3' while '3' is held -- and a
         * boot-protocol report with a duplicate usage is malformed. */
        bool dup = false;
        for (uint k = 0; k < n; k++) {
            if (r->keycode[k] == live_kc[i]) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            r->keycode[n++] = live_kc[i];
        }
    }
}

void hid_init(void) {
    memset(live_kc, 0, sizeof(live_kc));
    memset(live_mod, 0, sizeof(live_mod));
    memset(macro_kc, 0, sizeof(macro_kc));
    macro_mod = 0;

    memset(&sent, 0, sizeof(sent));

    cq_head = 0;
    cq_tail = 0;
    consumer_dropped = 0;
    consumer_held = false;
}

void hid_live_key(uint8_t slot, uint8_t mods, uint8_t keycode, bool down) {
    if (slot >= LIVE_SLOTS) {
        return;
    }
    live_kc[slot] = down ? keycode : 0;
    live_mod[slot] = down ? mods : 0;
}

void hid_macro_key(uint8_t mods, uint8_t keycode, bool down) {
    if (down) {
        macro_mod |= mods;
        if (keycode) {
            uint free_slot = MACRO_KEYS;
            for (uint i = 0; i < MACRO_KEYS; i++) {
                if (macro_kc[i] == keycode) {
                    return; /* already held */
                }
                if (!macro_kc[i] && free_slot == MACRO_KEYS) {
                    free_slot = i;
                }
            }
            if (free_slot < MACRO_KEYS) {
                macro_kc[free_slot] = keycode;
            }
        }
        return;
    }

    macro_mod &= (uint8_t)~mods;
    if (keycode) {
        for (uint i = 0; i < MACRO_KEYS; i++) {
            if (macro_kc[i] == keycode) {
                macro_kc[i] = 0;
            }
        }
    }
}

void hid_macro_release_all(void) {
    memset(macro_kc, 0, sizeof(macro_kc));
    macro_mod = 0;
}

bool hid_consumer_tap(uint16_t usage) {
    if ((uint32_t)(cq_head - cq_tail) >= CONSUMER_QUEUE) {
        consumer_dropped++;
        return false;
    }
    consumer_q[cq_head & CONSUMER_MASK] = usage;
    cq_head++;
    return true;
}

bool hid_idle(void) {
    hid_keyboard_report_t want;
    compose(&want);

    return memcmp(&want, &sent, sizeof(want)) == 0 && cq_head == cq_tail && !consumer_held;
}

uint32_t hid_consumer_dropped(void) {
    return consumer_dropped;
}

void hid_task(void) {
    /* Cheap pre-check; the authoritative one is inside hid_send. Covers
     * unmounted, suspended, and report-in-flight -- which also paces this
     * task to the endpoint's 1 ms bInterval with no timer of ours. While the
     * host is away nothing is lost: the composed state is absolute, and a
     * mid-macro player simply waits, because hid_idle() stays false. */
    if (!tud_hid_ready()) {
        return;
    }

    /* One report per call, keyboard first: a delayed keystroke is felt, a
     * volume tick delayed by a millisecond is not. */
    hid_keyboard_report_t want;
    compose(&want);
    if (memcmp(&want, &sent, sizeof(want)) != 0) {
        if (hid_send(USBD_REPORT_ID_KEYBOARD, &want, sizeof(want))) {
            sent = want;
        }
        return;
    }

    /* Consumer usages are one-shot: a usage report followed by an empty
     * (0x0000) release report, hence two reports per queued tap. */
    if (consumer_held) {
        uint16_t release = 0;
        if (hid_send(USBD_REPORT_ID_CONSUMER, &release, sizeof(release))) {
            consumer_held = false;
        }
        return;
    }
    if (cq_head != cq_tail) {
        uint16_t usage = consumer_q[cq_tail & CONSUMER_MASK];
        if (hid_send(USBD_REPORT_ID_CONSUMER, &usage, sizeof(usage))) {
            cq_tail++;
            consumer_held = true;
        }
    }
}
