/*
 * HID transport: owns the composed keyboard report and the consumer queue.
 *
 * One of the three files that call TinyUSB, with midi.c and rawhid.c, and all
 * three follow the same rule: every call is made with interrupts masked
 * (learnings.md, "HID send side").
 *
 * It holds no policy -- what a key does lives in the config (config.h) and is
 * dispatched by actions.c, which drives the two layers below. Two layers rather
 * than one because a macro plays while physical keys may be held, and both have
 * to appear in the same 6KRO report.
 *
 * State comes from actions.c, never from the event ring: that ring belongs to
 * the console and is only drained while DTR is asserted, and keys must type
 * with no terminal attached.
 */

#ifndef DETENT_HID_H
#define DETENT_HID_H

#include <stdbool.h>
#include <stdint.h>

void hid_init(void);

/* Live layer: a physically held input. `slot` is the key index for matrix keys
 * and CONFIG_KEYS + n for encoder n's switch. Idempotent -- it sets state, it
 * does not count presses. `keycode` may be 0 to contribute modifiers only. */
void hid_live_key(uint8_t slot, uint8_t mods, uint8_t keycode, bool down);

/* Macro layer: keys held by the running macro. */
void hid_macro_key(uint8_t mods, uint8_t keycode, bool down);

/* Drop everything the macro layer holds. Called when a macro ends so a missing
 * MACRO_RELEASE cannot leave a modifier stuck down forever. */
void hid_macro_release_all(void);

/* Queue a consumer usage (sent as the usage, then a 0x0000 release). Returns
 * false if the queue is full, so the caller can retry instead of losing it. */
bool hid_consumer_tap(uint16_t usage);

/* True when the composed report equals the one the host last accepted and no
 * consumer report is owed. The macro player advances only on this: without it,
 * two steps inside one endpoint interval collapse into a single diff and the
 * host never sees the first. */
bool hid_idle(void);

/* Consumer usages discarded because the queue was full, since boot. */
uint32_t hid_consumer_dropped(void);

/* Send at most one HID report, if the composed state differs from the last one
 * accepted or a consumer report is owed. Call every main-loop iteration. */
void hid_task(void);

#endif /* DETENT_HID_H */
