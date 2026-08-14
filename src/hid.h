/*
 * HID report generation: keyboard reports from the matrix state, consumer
 * (volume) reports from encoder movement. Reads state straight from matrix.c
 * and encoder.c -- deliberately NOT from the event ring, which belongs to the
 * console and is only drained while DTR is asserted; keys must type with no
 * terminal attached.
 */

#ifndef DETENT_HID_H
#define DETENT_HID_H

void hid_init(void);

/* Send at most one HID report if state changed or volume ticks are pending
 * and the IN endpoint is free. Call every main-loop iteration. */
void hid_task(void);

#endif /* DETENT_HID_H */
