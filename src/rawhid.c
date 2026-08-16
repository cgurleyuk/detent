#include "rawhid.h"

#include "proto.h"
#include "usb_descriptors.h"

#include "hardware/sync.h"
#include "tusb.h"

#include <string.h>

/*
 * Depth of the receive ring. Power of two so the wrap is a mask.
 *
 * A single "latest frame" slot would be wrong, not merely small: TinyUSB re-arms
 * the OUT endpoint into the same buffer the instant tud_hid_set_report_cb
 * returns, so a second frame arriving before the main loop ran would overwrite
 * the first with nothing to show for it. Four is enough for a host that pipelines
 * a little without waiting; past that the protocol is being used wrongly and the
 * drop counter is the honest answer.
 */
#define RX_RING 4u
#define RX_MASK (RX_RING - 1u)

static uint8_t rx[RX_RING][PROTO_FRAME_SIZE];

/*
 * Single producer (tud_task, which is mutex-guarded so it never nests in
 * itself), single consumer (proto_task, which never prints and so can never be
 * nested inside the producer). One core, so the only hazard left is the
 * compiler: volatile keeps the indices off the optimizer's speculation list,
 * and the barrier below keeps the payload copy from sinking past the head store.
 * That is the whole reason the receive path needs no interrupt masking.
 */
static volatile uint32_t rx_head, rx_tail;

static uint32_t received, dropped;

/*
 * Same rule as hid.c and midi.c: pico_stdio_usb runs tud_task() from a
 * low-priority IRQ, and both that task and this write lock TinyUSB's
 * _usbd_mutex. If the IRQ preempts us mid-claim it blocks forever on a mutex
 * owned by the thread it interrupted, so the call is made with interrupts
 * masked.
 *
 * Report ID 0: the raw interface's report descriptor declares none, so
 * tud_hid_n_report() puts the 64 payload bytes on the wire with no prefix byte.
 */
bool rawhid_send(const void *frame) {
    uint32_t save = save_and_disable_interrupts();
    bool ok = tud_hid_n_ready(USBD_HID_ITF_RAWHID) &&
              tud_hid_n_report(USBD_HID_ITF_RAWHID, 0, frame, PROTO_FRAME_SIZE);
    restore_interrupts(save);
    return ok;
}

void rawhid_init(void) {
    rx_head = 0;
    rx_tail = 0;
    received = 0;
    dropped = 0;
}

void rawhid_rx_frame(const uint8_t *data, uint16_t len) {
    /*
     * A short report is a malformed frame, not a partial one -- there is no
     * reassembly here, one report is one frame. Dropping it silently is right:
     * the host is strictly synchronous, so it will time out waiting for the
     * reply and resync with a HELLO, which is a better outcome than acting on
     * half a header.
     */
    if (len < PROTO_FRAME_SIZE) {
        dropped++;
        return;
    }

    if (rx_head - rx_tail >= RX_RING) {
        dropped++;
        return;
    }

    memcpy(rx[rx_head & RX_MASK], data, PROTO_FRAME_SIZE);

    /* Publish only after the copy has landed. */
    __compiler_memory_barrier();
    rx_head++;
    received++;
}

bool rawhid_recv(void *frame) {
    if (rx_head == rx_tail) {
        return false;
    }
    memcpy(frame, rx[rx_tail & RX_MASK], PROTO_FRAME_SIZE);
    __compiler_memory_barrier();
    rx_tail++;
    return true;
}

bool rawhid_mounted(void) {
    /*
     * tud_mounted(), NOT tud_hid_n_ready(). They read as synonyms and are not:
     * tud_hid_n_ready() is `tud_ready() && ep_in != 0 && !usbd_edpt_busy(ep_in)`,
     * so it goes false for as long as a report is in flight. Using it here made
     * every single response look like the host had gone away, and proto.c's
     * "different host, start over" edge then wiped the transfer -- so the first
     * READ_CHUNK after a READ_BEGIN always failed with ERR_SEQUENCE.
     *
     * The endpoint-busy term belongs in rawhid_send(), which is the one place
     * that must not write to a busy endpoint. It has no business in a question
     * about whether a host is there.
     */
    return tud_mounted();
}

uint32_t rawhid_received(void) {
    return received;
}

uint32_t rawhid_dropped(void) {
    return dropped;
}
