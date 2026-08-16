#include "midi.h"

#include "hardware/sync.h"
#include "tusb.h"

#include <string.h>

/*
 * Outgoing messages, as ready-made 4-byte USB-MIDI packets. Power of two so the
 * wrap is a mask. Thirty-two because the queue has one hard floor: every input
 * on the board can hold a note (16 keys + 2 shaft switches), and
 * midi_all_notes_off() must be able to release all of them in a single call
 * without dropping one. Past that the host is not reading, and banking more
 * would only make the board play a stale performance when it comes back.
 */
#define MIDI_QUEUE 32u
#define MIDI_MASK (MIDI_QUEUE - 1u)

/*
 * Slots the ordinary traffic may not touch, reserved for Note Off. A dropped
 * Note On is a missing note; a dropped Note Off is a note that hangs in the DAW
 * until someone finds the panic button. Keeping headroom means the off that
 * pairs with an accepted on always fits.
 */
#define MIDI_URGENT_RESERVE 4u

/* Cable 0 of 1. The cable number occupies the high nibble of the first byte of
 * every packet, and this device declares exactly one virtual cable. */
#define MIDI_CABLE 0u

/* Code Index Numbers: the low nibble of that first byte. For channel voice
 * messages the CIN is just the status nibble. */
#define MIDI_CIN_NOTE_OFF 0x8u
#define MIDI_CIN_NOTE_ON  0x9u
#define MIDI_CIN_CC       0xBu

#define MIDI_STATUS_NOTE_OFF 0x80u
#define MIDI_STATUS_NOTE_ON  0x90u
#define MIDI_STATUS_CC       0xB0u

#define MIDI_NOTES 128u
#define NOT_SOUNDING 0xFFu

static uint8_t queue[MIDI_QUEUE][4];
static uint32_t q_head, q_tail;
static uint32_t dropped;

/*
 * Channel of each sounding note, or NOT_SOUNDING. One array rather than a
 * bitmap plus a channel: midi_all_notes_off() then replays exactly the
 * (channel, note) pairs that were started, which stays correct even if the
 * config's channel changes under it (step 6 can do that).
 */
static uint8_t note_ch[MIDI_NOTES];

static bool was_mounted;

/*
 * Same rule as hid.c: pico_stdio_usb runs tud_task() from a low-priority IRQ,
 * and both that task and our write lock TinyUSB's _usbd_mutex. If the IRQ
 * preempts us mid-claim it blocks forever on a mutex owned by the thread it
 * interrupted, so the call is made with interrupts masked.
 *
 * tud_midi_packet_write, not tud_midi_stream_write: the packet form is
 * all-or-nothing (it checks the FIFO has 4 bytes free and returns false
 * otherwise), while the stream form can consume part of a message and leave the
 * remainder in driver-internal state -- nothing to build a retry loop on.
 */
static bool midi_write(const uint8_t packet[4]) {
    uint32_t save = save_and_disable_interrupts();
    bool ok = tud_midi_mounted() && tud_midi_packet_write(packet);
    restore_interrupts(save);
    return ok;
}

static bool midi_push(uint8_t cin, uint8_t status, uint8_t data1, uint8_t data2,
                      bool urgent) {
    uint32_t used = q_head - q_tail;
    uint32_t limit = urgent ? MIDI_QUEUE : MIDI_QUEUE - MIDI_URGENT_RESERVE;
    if (used >= limit) {
        dropped++;
        return false;
    }

    uint8_t *p = queue[q_head & MIDI_MASK];
    p[0] = (uint8_t)((MIDI_CABLE << 4) | cin);
    p[1] = status;
    p[2] = data1;
    p[3] = data2;
    q_head++;
    return true;
}

void midi_init(void) {
    q_head = 0;
    q_tail = 0;
    dropped = 0;
    was_mounted = false;
    memset(note_ch, NOT_SOUNDING, sizeof(note_ch));
}

bool midi_note(uint8_t channel, uint8_t note, uint8_t velocity, bool on) {
    if (note >= MIDI_NOTES) {
        return true; /* nothing to play; consume the trigger rather than retry */
    }
    channel &= 0x0Fu;
    velocity &= 0x7Fu;

    if (!on) {
        /* Urgent, and unconditional: a Note Off for a note we did not start
         * still costs nothing, while skipping one can hang a note. */
        note_ch[note] = NOT_SOUNDING;
        return midi_push(MIDI_CIN_NOTE_OFF, (uint8_t)(MIDI_STATUS_NOTE_OFF | channel),
                         note, 0, true);
    }

    if (!midi_push(MIDI_CIN_NOTE_ON, (uint8_t)(MIDI_STATUS_NOTE_ON | channel),
                   note, velocity, false)) {
        return false;
    }
    note_ch[note] = channel;
    return true;
}

bool midi_cc(uint8_t channel, uint8_t cc, uint8_t value) {
    return midi_push(MIDI_CIN_CC, (uint8_t)(MIDI_STATUS_CC | (channel & 0x0Fu)),
                     cc & 0x7Fu, value & 0x7Fu, false);
}

void midi_all_notes_off(void) {
    for (uint i = 0; i < MIDI_NOTES; i++) {
        if (note_ch[i] != NOT_SOUNDING) {
            (void)midi_note(note_ch[i], (uint8_t)i, 0, false);
        }
    }
}

uint32_t midi_dropped(void) {
    return dropped;
}

bool midi_mounted(void) {
    uint32_t save = save_and_disable_interrupts();
    bool ok = tud_midi_mounted();
    restore_interrupts(save);
    return ok;
}

void midi_task(void) {
    bool mounted = midi_mounted();

    /*
     * A host that went away and came back has no idea what it was playing, and
     * neither should we: drop the backlog and forget the sounding notes rather
     * than resuming a performance from before the unplug.
     */
    if (mounted != was_mounted) {
        was_mounted = mounted;
        q_tail = q_head;
        memset(note_ch, NOT_SOUNDING, sizeof(note_ch));
    }
    if (!mounted) {
        return;
    }

    /*
     * Drain whatever the host sent us. Nothing consumes MIDI in yet, but
     * tud_midi_packet_read() is also what re-arms the OUT endpoint, and an
     * unread bulk OUT NAKs forever once its FIFO fills -- a DAW sending clock
     * would get there in seconds. This is the seam for host-driven features
     * later. Bounded by the 64-byte RX FIFO, and again by the loop counter so
     * that a host feeding us flat out cannot starve the rest of the main loop.
     */
    for (uint i = 0; i < CFG_TUD_MIDI_RX_BUFSIZE / 4; i++) {
        uint8_t in[4];
        uint32_t save = save_and_disable_interrupts();
        bool got = tud_midi_packet_read(in);
        restore_interrupts(save);
        if (!got) {
            break;
        }
    }

    /* One message per call, like hid_task(): the loop comes back around in
     * microseconds, and a full TX FIFO simply leaves it queued. */
    if (q_head != q_tail && midi_write(queue[q_tail & MIDI_MASK])) {
        q_tail++;
    }
}
