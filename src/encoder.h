/*
 * Quadrature decoding and switch debounce for both rotary encoders. Emits
 * EV_ENC_CW / EV_ENC_CCW (one per mechanical detent) and EV_ENC_SW_DOWN/UP.
 */

#ifndef DETENT_ENCODER_H
#define DETENT_ENCODER_H

#include <stdbool.h>
#include <stdint.h>

void encoder_init(void);

/* One sample of both encoders. Call every ENCODER_POLL_PERIOD_US. */
void encoder_poll(void);

/* Accumulated detent position since boot, signed, clockwise positive. */
int32_t encoder_position(uint8_t index);

/* Debounced shaft switch state, true = pressed. Exposed alongside the position
 * so actions.c can read both without touching the console's event ring. */
bool encoder_switch(uint8_t index);

#endif /* DETENT_ENCODER_H */
