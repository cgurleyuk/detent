/*
 * USB-MIDI transport. The MIDI half of what hid.c is for HID: it owns the
 * outgoing message queue and the sounding-note bookkeeping, and holds no policy
 * -- what an input plays lives in the config and is dispatched by actions.c.
 *
 * Together with hid.c this is the only other file that calls TinyUSB, and it
 * follows the same rule: every call is made with interrupts masked, because
 * pico_stdio_usb services tud_task() from an IRQ that would otherwise deadlock
 * against our endpoint claim (learnings.md, "HID send side").
 */

#ifndef DETENT_MIDI_H
#define DETENT_MIDI_H

#include <stdbool.h>
#include <stdint.h>

void midi_init(void);

/* Note On (or Note Off when `on` is false) on `channel` (0..15). Returns false
 * if the queue was full, so a caller with an edge to retry from can keep it.
 * Note Offs are never refused while any note is sounding -- see midi.c. */
bool midi_note(uint8_t channel, uint8_t note, uint8_t velocity, bool on);

/* Control Change. Returns false if the queue was full. */
bool midi_cc(uint8_t channel, uint8_t cc, uint8_t value);

/* Note Off for every note this file believes is sounding. Called on a mode
 * switch, so a note started in the outgoing layer cannot hang in the DAW.
 * Explicit offs rather than CC 123 (All Notes Off): we know exactly what we
 * started, and CC 123 is not honored everywhere. */
void midi_all_notes_off(void);

/* Messages discarded because the queue was full, since boot. */
uint32_t midi_dropped(void);

/* Whether the host has configured the MIDI interface (console `s`). */
bool midi_mounted(void);

/* Send at most one queued message, and discard anything the host sent us.
 * Call every main-loop iteration. */
void midi_task(void);

#endif /* DETENT_MIDI_H */
