#include "matrix.h"

#include "board_pins.h"
#include "events.h"

#include "hardware/gpio.h"
#include "hardware/timer.h"

#define MATRIX_KEYS (MATRIX_ROWS * MATRIX_COLS)

/* Debounced state, bit (row * MATRIX_COLS + col). 1 = pressed. */
static uint16_t stable;

/* Consecutive samples each key has disagreed with `stable`. */
static uint8_t disagree[MATRIX_KEYS];

void matrix_init(void) {
    gpio_init_mask(COL_MASK | ROW_MASK);

    /*
     * Columns drive, rows sense. This is forced by the diode orientation
     * (cathode toward the rows): a row can only be pulled up through a diode
     * from a column that is high.
     */
    gpio_set_dir_out_masked(COL_MASK);
    gpio_put_masked(COL_MASK, 0);

    gpio_set_dir_in_masked(ROW_MASK);
    /* No masked pull API, so per pin. Pull-down: an unselected row must read 0,
     * and the pull-down is also the only path that discharges the row net. */
    for (uint i = 0; i < MATRIX_ROWS; i++) {
        gpio_pull_down(ROW0_PIN + i);
    }

    stable = 0;
    for (uint i = 0; i < MATRIX_KEYS; i++) {
        disagree[i] = 0;
    }
}

void matrix_scan(void) {
    uint16_t sampled = 0;

    for (uint col = 0; col < MATRIX_COLS; col++) {
        /*
         * Drive exactly one column high; the rest stay driven low rather than
         * floating. That is safe here -- their diodes are reverse-biased, so a
         * low column cannot sink a selected column's current -- and it avoids
         * leaving undriven nets to pick up noise.
         */
        gpio_put_masked(COL_MASK, 1u << (COL0_PIN + col));
        busy_wait_us_32(MATRIX_SETTLE_US);

        uint32_t rows = (gpio_get_all() & ROW_MASK) >> ROW0_PIN;
        for (uint row = 0; row < MATRIX_ROWS; row++) {
            if (rows & (1u << row)) {
                sampled |= (uint16_t)(1u << (row * MATRIX_COLS + col));
            }
        }
    }

    gpio_put_masked(COL_MASK, 0);

    /* Integrate: a key only changes state after MATRIX_DEBOUNCE_SAMPLES
     * consecutive scans disagree with the accepted state. */
    for (uint i = 0; i < MATRIX_KEYS; i++) {
        uint16_t bit = (uint16_t)(1u << i);
        bool now = (sampled & bit) != 0;
        bool was = (stable & bit) != 0;

        if (now == was) {
            disagree[i] = 0;
            continue;
        }

        if (++disagree[i] >= MATRIX_DEBOUNCE_SAMPLES) {
            disagree[i] = 0;
            stable ^= bit;
            events_push(now ? EV_KEY_DOWN : EV_KEY_UP, (uint8_t)i, 0);
        }
    }
}

uint16_t matrix_state(void) {
    return stable;
}
