/*
 * Fixed-size event ring shared by the input scanners and the USB console.
 *
 * Why this exists rather than printing directly from the scanners: when a host
 * has the CDC port open but stops draining it, stdio_usb_out_chars blocks for
 * up to PICO_STDIO_USB_STDOUT_TIMEOUT_US (500 ms). Buffering keeps that stall
 * out of the scan path, so key and encoder timing stay honest and we only lose
 * the oldest console output.
 *
 * Single producer, single consumer, both on core 0's main loop -- no locking.
 */

#ifndef DETENT_EVENTS_H
#define DETENT_EVENTS_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    EV_KEY_DOWN,
    EV_KEY_UP,
    EV_ENC_CW,
    EV_ENC_CCW,
    EV_ENC_SW_DOWN,
    EV_ENC_SW_UP,
} event_type_t;

typedef struct {
    uint8_t type;         /* event_type_t */
    uint8_t id;           /* key index (row * MATRIX_COLS + col), or encoder index */
    int32_t value;        /* encoder position for EV_ENC_CW/CCW, else 0 */
    uint32_t timestamp_ms;
} event_t;

/* Push an event, stamping it with the current time. Drops the oldest entry if
 * the ring is full, and counts the drop. */
void events_push(event_type_t type, uint8_t id, int32_t value);

/* Pop the oldest event into *out. Returns false if the ring is empty. */
bool events_pop(event_t *out);

/* Total events discarded because the ring was full, since boot. */
uint32_t events_dropped(void);

#endif /* DETENT_EVENTS_H */
