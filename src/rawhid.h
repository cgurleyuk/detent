/*
 * The config protocol's transport: fixed-size frames in and out of the second
 * HID interface. What hid.c is to keystrokes and midi.c is to notes, this is to
 * protocol frames -- it moves bytes and holds no policy. What a frame *means*
 * lives in proto.c.
 *
 * The third and last file that calls TinyUSB, and it follows the same rule as
 * the other two: every call is made with interrupts masked, because
 * pico_stdio_usb services tud_task() from an IRQ that would otherwise deadlock
 * against our endpoint claim (learnings.md, "HID send side").
 */

#ifndef DETENT_RAWHID_H
#define DETENT_RAWHID_H

#include <stdbool.h>
#include <stdint.h>

void rawhid_init(void);

/*
 * Deliberately no rawhid_mounted(). The obvious spelling of it,
 * tud_hid_n_ready(), is not a mount check at all -- it also goes false while a
 * report is in flight -- and proto.c used it to decide the host had gone away,
 * which raced every response against the next request. Nothing needs the
 * question: the protocol resets on HELLO, not on a guess about who is there.
 */

/* Pop one received frame into `frame` (PROTO_FRAME_SIZE bytes). False when
 * none is waiting. */
bool rawhid_recv(void *frame);

/* Queue one frame for the IN endpoint. False when the endpoint is busy or the
 * interface is not mounted, in which case the caller still owns the frame and
 * should retry -- exactly like hid_task()'s send. */
bool rawhid_send(const void *frame);

/* Frames accepted, and frames lost to a full receive ring, since boot. A
 * non-zero drop count means a host sent without waiting for a reply. */
uint32_t rawhid_received(void);
uint32_t rawhid_dropped(void);

/*
 * Hand a frame that arrived on the OUT endpoint to the ring. Called from
 * tud_hid_set_report_cb in usb_descriptors.c.
 *
 * RUNS IN tud_task() CONTEXT -- either the pico_stdio_usb IRQ, or nested inside
 * a printf on the main loop, since stdio_usb.c also pumps tud_task() while it
 * holds the stdio mutex. So it copies and returns: it must never print (that
 * would re-enter a mutex this thread may already hold) and must never touch the
 * config.
 */
void rawhid_rx_frame(const uint8_t *data, uint16_t len);

#endif /* DETENT_RAWHID_H */
