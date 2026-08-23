/*
 * Quadrature decoding for both rotary encoders, and shaft switch debounce on a
 * board that has shaft switches. Emits EV_ENC_CW / EV_ENC_CCW (one per
 * mechanical detent) and, when BOARD_HAS_ENC_SW, EV_ENC_SW_DOWN/UP.
 */

#ifndef DETENT_ENCODER_H
#define DETENT_ENCODER_H

#include "board_pins.h"

#include <stdbool.h>
#include <stdint.h>

void encoder_init(void);

/* One sample of both encoders. Call every ENCODER_POLL_PERIOD_US. */
void encoder_poll(void);

/* Accumulated detent position since boot, signed, clockwise positive. */
int32_t encoder_position(uint8_t index);

#if BOARD_HAS_ENC_SW
/* Debounced shaft switch state, true = pressed. Exposed alongside the position
 * so actions.c can read both without touching the console's event ring.
 *
 * Absent rather than always-false on a switchless board, so that every caller
 * has to say what it does without one instead of silently reading "up". */
bool encoder_switch(uint8_t index);
#endif

#endif /* DETENT_ENCODER_H */
