/*
 * detent hardware description: pin assignments and scan timing.
 *
 * This is the one file to edit if the board changes. Nothing here calls into
 * the SDK -- it is plain constants so the numbers stay in a single place.
 */

#ifndef DETENT_BOARD_PINS_H
#define DETENT_BOARD_PINS_H

/* --- Key matrix ---------------------------------------------------------- */

/*
 * 4x4 mechanical switches with 1N4148W diodes, cathode toward the ROW lines.
 * Current therefore flows COL -> switch -> diode -> ROW, which forces the
 * scan direction: columns are the driven side, rows are sensed.
 */
#define MATRIX_COLS 4
#define MATRIX_ROWS 4

#define COL0_PIN 0
#define COL1_PIN 1
#define COL2_PIN 2
#define COL3_PIN 3

#define ROW0_PIN 4
#define ROW1_PIN 5
#define ROW2_PIN 6
#define ROW3_PIN 7

#define COL_MASK (0xFu << COL0_PIN) /* GPIO 0-3 */
#define ROW_MASK (0xFu << ROW0_PIN) /* GPIO 4-7 */

/* --- Rotary encoders ----------------------------------------------------- */

#define ENC_COUNT 2

#define ENC0_A_PIN  8
#define ENC0_B_PIN  9
#define ENC0_SW_PIN 10

#define ENC1_A_PIN  11
#define ENC1_B_PIN  12
#define ENC1_SW_PIN 13

/*
 * Quadrature counts per mechanical detent. EC11-style encoders emit a full
 * 4-state cycle between detents.
 */
#define ENC_COUNTS_PER_DETENT 4

/* --- Timing -------------------------------------------------------------- */

/*
 * Settle delay after selecting a column, before sampling the rows.
 *
 * The fast edge does not matter; the slow one is a row *falling* after a key
 * releases, because the only discharge path is the internal pull-down (the
 * diode is reverse-biased toward a low column). RP2040 R_PD is 50-80 kohm and
 * the row net is roughly 25 pF (4 diodes + pads + trace), so tau ~= 2 us.
 * 20 us is a 10x margin and still only 80 us for a full 4-column scan, well
 * inside the 1 ms scan budget. Raise it if long row traces cause sticking.
 */
#define MATRIX_SETTLE_US 20

#define MATRIX_SCAN_PERIOD_US 1000

/*
 * Encoders are polled 4x faster than the matrix. A 20-detent EC11 flicked at
 * ~10 rev/s produces a quadrature edge every ~1.25 ms; sampling at 1 ms would
 * give barely one sample per edge and drop counts. 250 us gives 5x margin, and
 * costs nothing at 125 MHz.
 */
#define ENCODER_POLL_PERIOD_US 250

/* Consecutive agreeing samples required to accept a change. */
#define MATRIX_DEBOUNCE_SAMPLES 5  /* x 1 ms   = 5 ms */
#define ENC_SW_DEBOUNCE_SAMPLES 20 /* x 250 us = 5 ms */

#endif /* DETENT_BOARD_PINS_H */
