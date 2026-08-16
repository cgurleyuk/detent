/*
 * 4x4 key matrix scanning with per-key debounce. Emits EV_KEY_DOWN/EV_KEY_UP
 * into the event ring; knows nothing about USB.
 */

#ifndef DETENT_MATRIX_H
#define DETENT_MATRIX_H

#include <stdint.h>

void matrix_init(void);

/* One full scan of all columns. Call every MATRIX_SCAN_PERIOD_US. */
void matrix_scan(void);

/* Debounced key state, bit (row * MATRIX_COLS + col). Mostly for debugging. */
uint16_t matrix_state(void);

#endif /* DETENT_MATRIX_H */
