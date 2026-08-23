#include "encoder.h"

#include "board_pins.h"
#include "events.h"

#include "hardware/gpio.h"

/*
 * Standard 16-entry quadrature transition table, indexed by (prev << 2) | cur
 * where each 2-bit state is (A << 1) | B.
 *
 * Preferred over a hand-written Gray-code state machine because it is
 * branch-free and rejects contact bounce for free: an impossible transition
 * (both lines appearing to change at once, or no change at all) contributes 0
 * and the state simply re-latches.
 */
static const int8_t ENC_LUT[16] = {
     0, -1, +1,  0,
    +1,  0,  0, -1,
    -1,  0,  0, +1,
     0, +1, -1,  0,
};

/*
 * The shaft switch is compiled out entirely on a board that does not have one
 * (BOARD_HAS_ENC_SW). Not merely left unbound: an unrouted pin has no number to
 * pull up and no state to report, and encoder_switch() answering "up" forever
 * would have the console describe hardware that is not there.
 */
typedef struct {
    uint8_t a_pin;
    uint8_t b_pin;
#if BOARD_HAS_ENC_SW
    uint8_t sw_pin;
#endif

    uint8_t prev_ab;   /* last (A << 1) | B */
    int8_t acc;        /* quadrature counts since the last detent */
    int32_t position;  /* detents since boot */

#if BOARD_HAS_ENC_SW
    bool sw_pressed;   /* debounced, true = pressed */
    uint8_t sw_disagree;
#endif
} encoder_t;

static encoder_t encoders[ENC_COUNT] = {
#if BOARD_HAS_ENC_SW
    { .a_pin = ENC0_A_PIN, .b_pin = ENC0_B_PIN, .sw_pin = ENC0_SW_PIN },
    { .a_pin = ENC1_A_PIN, .b_pin = ENC1_B_PIN, .sw_pin = ENC1_SW_PIN },
#else
    { .a_pin = ENC0_A_PIN, .b_pin = ENC0_B_PIN },
    { .a_pin = ENC1_A_PIN, .b_pin = ENC1_B_PIN },
#endif
};

static uint8_t read_ab(const encoder_t *e, uint32_t gpio) {
    return (uint8_t)((((gpio >> e->a_pin) & 1u) << 1) | ((gpio >> e->b_pin) & 1u));
}

void encoder_init(void) {
    uint32_t gpio;

    for (uint i = 0; i < ENC_COUNT; i++) {
        encoder_t *e = &encoders[i];
#if BOARD_HAS_ENC_SW
        const uint8_t pins[] = { e->a_pin, e->b_pin, e->sw_pin };
#else
        const uint8_t pins[] = { e->a_pin, e->b_pin };
#endif
        for (uint p = 0; p < count_of(pins); p++) {
            gpio_init(pins[p]);
            gpio_set_dir(pins[p], GPIO_IN);
            gpio_pull_up(pins[p]); /* EC11 contacts short to ground */
        }
    }

    /*
     * Latch whatever state the encoders are actually resting in, rather than
     * assuming a rest value. EC11 variants rest at either 00 or 11, so the only
     * portable reference is the position at boot: it defines acc == 0, and
     * because detents are emitted per +/-4 counts relative to it, the phase
     * cannot drift afterwards.
     */
    gpio = gpio_get_all();
    for (uint i = 0; i < ENC_COUNT; i++) {
        encoder_t *e = &encoders[i];
        e->prev_ab = read_ab(e, gpio);
        e->acc = 0;
        e->position = 0;
#if BOARD_HAS_ENC_SW
        e->sw_pressed = ((gpio >> e->sw_pin) & 1u) == 0u;
        e->sw_disagree = 0;
#endif
    }
}

void encoder_poll(void) {
    /* One read for both encoders keeps their samples coherent. */
    uint32_t gpio = gpio_get_all();

    for (uint i = 0; i < ENC_COUNT; i++) {
        encoder_t *e = &encoders[i];

        uint8_t cur = read_ab(e, gpio);
        e->acc = (int8_t)(e->acc + ENC_LUT[(e->prev_ab << 2) | cur]);
        e->prev_ab = cur;

        if (e->acc >= ENC_COUNTS_PER_DETENT) {
            e->acc = (int8_t)(e->acc - ENC_COUNTS_PER_DETENT);
            e->position++;
            events_push(EV_ENC_CW, (uint8_t)i, e->position);
        } else if (e->acc <= -ENC_COUNTS_PER_DETENT) {
            e->acc = (int8_t)(e->acc + ENC_COUNTS_PER_DETENT);
            e->position--;
            events_push(EV_ENC_CCW, (uint8_t)i, e->position);
        }

#if BOARD_HAS_ENC_SW
        bool sw_now = ((gpio >> e->sw_pin) & 1u) == 0u; /* active low */
        if (sw_now == e->sw_pressed) {
            e->sw_disagree = 0;
        } else if (++e->sw_disagree >= ENC_SW_DEBOUNCE_SAMPLES) {
            e->sw_disagree = 0;
            e->sw_pressed = sw_now;
            events_push(sw_now ? EV_ENC_SW_DOWN : EV_ENC_SW_UP, (uint8_t)i, 0);
        }
#endif
    }
}

int32_t encoder_position(uint8_t index) {
    return (index < ENC_COUNT) ? encoders[index].position : 0;
}

#if BOARD_HAS_ENC_SW
bool encoder_switch(uint8_t index) {
    return (index < ENC_COUNT) ? encoders[index].sw_pressed : false;
}
#endif
