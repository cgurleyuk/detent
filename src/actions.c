#include "actions.h"

#include "board_pins.h"
#include "config.h"
#include "encoder.h"
#include "hid.h"
#include "matrix.h"

#include "pico/time.h"

/*
 * Cap on unserviced detents per encoder. With the host stalled (suspended,
 * endpoint busy) an unbounded backlog would keep firing long after the knob
 * stopped; 8 is ~16 ms of catch-up at two reports per tick. Positions are
 * absolute, so nothing is lost while the endpoint is merely busy -- only the
 * clamp forgets, and only when the host has genuinely gone away.
 */
#define ENC_PENDING_MAX 8

/* Pending macro invocations. Power of two so the wrap is a mask. Four is a
 * human mashing the key faster than a macro can play; beyond that, dropping and
 * counting beats queueing minutes of typing. */
#define MACRO_QUEUE 4u
#define MACRO_QUEUE_MASK (MACRO_QUEUE - 1u)

/* An invocation with no config slot: a single step carried inline. Encoder
 * rotation bound to ACTION_KEY needs it -- a detent has no release edge, so the
 * key has to be tapped, and a tap is a two-report sequence that only the player
 * can pace. */
#define MACRO_SLOT_INLINE 0xFFu

typedef struct {
    uint8_t slot;
    macro_step_t inline_step; /* used only when slot == MACRO_SLOT_INLINE */
} invocation_t;

static uint16_t last_keys;
static int32_t last_pos[ENC_COUNT];
static bool last_sw[ENC_COUNT];
static int32_t pending[ENC_COUNT]; /* unserviced detents, CW positive */

static invocation_t queue[MACRO_QUEUE];
static uint32_t q_head, q_tail;
static uint32_t macros_dropped;

static struct {
    bool active;
    invocation_t inv;
    uint8_t step;
    bool tap_release;          /* the release half of a MACRO_TAP is owed */
    absolute_time_t resume_at; /* MACRO_DELAY deadline; nil_time = none */
} player;

/* --- Macro queue ---------------------------------------------------------- */

static bool macro_enqueue(const invocation_t *inv) {
    if ((uint32_t)(q_head - q_tail) >= MACRO_QUEUE) {
        return false;
    }
    queue[q_head & MACRO_QUEUE_MASK] = *inv;
    q_head++;
    return true;
}

static bool macro_enqueue_slot(uint8_t slot) {
    if (slot >= MACRO_SLOTS) {
        return true; /* nothing to play; consume the trigger rather than retry */
    }
    invocation_t inv = { .slot = slot, .inline_step = { 0 } };
    return macro_enqueue(&inv);
}

static bool macro_enqueue_tap(uint8_t mods, uint16_t keycode) {
    invocation_t inv = {
        .slot = MACRO_SLOT_INLINE,
        .inline_step = { .op = MACRO_TAP, .arg8 = mods, .arg16 = keycode },
    };
    return macro_enqueue(&inv);
}

/* --- Dispatch ------------------------------------------------------------- */

/*
 * A held input (matrix key or encoder shaft switch), on either edge.
 * `live_slot` is the key index, or CONFIG_KEYS + n for encoder n's switch.
 */
static void dispatch_hold(uint8_t live_slot, const action_t *a, bool down) {
    switch (a->type) {
    case ACTION_KEY:
        hid_live_key(live_slot, a->arg8, (uint8_t)a->arg16, down);
        break;
    case ACTION_CONSUMER:
        /* One-shot, so the down edge only. A full queue drops it -- there is no
         * edge left to retry from, and hid.c counts the loss. */
        if (down) {
            (void)hid_consumer_tap(a->arg16);
        }
        break;
    case ACTION_MACRO:
        if (down && !macro_enqueue_slot(a->arg8)) {
            macros_dropped++;
        }
        break;
    default:
        /* ACTION_NONE, and the MIDI/mode values reserved for step 4. */
        break;
    }
}

/* One encoder detent. Returns false when the target queue was full, leaving the
 * detent pending so the next call retries it. */
static bool dispatch_rotation(const action_t *a) {
    switch (a->type) {
    case ACTION_CONSUMER:
        return hid_consumer_tap(a->arg16);
    case ACTION_KEY:
        return macro_enqueue_tap(a->arg8, a->arg16);
    case ACTION_MACRO:
        return macro_enqueue_slot(a->arg8);
    default:
        return true; /* nothing bound: consume the detent */
    }
}

/* --- Macro player --------------------------------------------------------- */

static const macro_step_t *macro_program(const invocation_t *inv, uint8_t *len) {
    if (inv->slot == MACRO_SLOT_INLINE) {
        *len = 1;
        return &inv->inline_step;
    }
    *len = MACRO_STEPS;
    return config_active()->macro[inv->slot];
}

static void macro_finish(void) {
    /* Unconditionally, not just for keys we tracked: a macro that forgets a
     * MACRO_RELEASE must not leave a modifier stuck down forever. */
    hid_macro_release_all();
    player.active = false;
}

static void macro_tick(void) {
    if (!player.active) {
        if (q_head == q_tail) {
            return;
        }
        player.inv = queue[q_tail & MACRO_QUEUE_MASK];
        q_tail++;
        player.step = 0;
        player.tap_release = false;
        player.resume_at = nil_time;
        player.active = true;
    }

    /* A MACRO_DELAY in progress. Deadline, not sleep: the matrix keeps
     * scanning and the console keeps draining through a 500 ms step. */
    if (!time_reached(player.resume_at)) {
        return;
    }

    /*
     * The pacing rule. Advancing before the previous step's report was accepted
     * would let two steps collapse into one diff -- "tap t, tap t" would reach
     * the host as a single keypress. hid_idle() is also what keeps this loop
     * from spinning: it is false until the endpoint takes the report, so the
     * player runs at the 1 ms bInterval with no timer of its own.
     */
    if (!hid_idle()) {
        return;
    }

    uint8_t len;
    const macro_step_t *prog = macro_program(&player.inv, &len);
    if (player.step >= len) {
        macro_finish();
        return;
    }

    const macro_step_t *s = &prog[player.step];
    switch (s->op) {
    case MACRO_PRESS:
        hid_macro_key(s->arg8, (uint8_t)s->arg16, true);
        player.step++;
        break;
    case MACRO_RELEASE:
        hid_macro_key(s->arg8, (uint8_t)s->arg16, false);
        player.step++;
        break;
    case MACRO_TAP:
        /* Two visits, two reports. */
        if (!player.tap_release) {
            hid_macro_key(s->arg8, (uint8_t)s->arg16, true);
            player.tap_release = true;
        } else {
            hid_macro_key(s->arg8, (uint8_t)s->arg16, false);
            player.tap_release = false;
            player.step++;
        }
        break;
    case MACRO_DELAY:
        player.resume_at = make_timeout_time_ms(s->arg16);
        player.step++;
        break;
    case MACRO_CONSUMER:
        if (hid_consumer_tap(s->arg16)) {
            player.step++;
        }
        break;
    case MACRO_END:
    default:
        /* Unknown ops end the macro rather than hang on it: a config written by
         * a newer host must fail safe. */
        macro_finish();
        break;
    }
}

/* --- Task ----------------------------------------------------------------- */

void actions_init(void) {
    last_keys = 0;
    q_head = 0;
    q_tail = 0;
    macros_dropped = 0;

    player.active = false;
    player.resume_at = nil_time;

    for (uint i = 0; i < ENC_COUNT; i++) {
        last_pos[i] = encoder_position((uint8_t)i);
        last_sw[i] = encoder_switch((uint8_t)i);
        pending[i] = 0;
    }
}

void actions_task(void) {
    const detent_config_t *cfg = config_active();

    /* Matrix edges. State-diffed rather than event-driven, because the event
     * ring is the console's and is only drained while DTR is asserted. */
    uint16_t keys = matrix_state();
    uint16_t changed = keys ^ last_keys;
    if (changed) {
        for (uint i = 0; i < CONFIG_KEYS; i++) {
            uint16_t bit = (uint16_t)(1u << i);
            if (changed & bit) {
                dispatch_hold((uint8_t)i, &cfg->key[i], (keys & bit) != 0);
            }
        }
        last_keys = keys;
    }

    for (uint i = 0; i < ENC_COUNT; i++) {
        /* Shaft switch: a held input, so the same path as a matrix key. */
        bool sw = encoder_switch((uint8_t)i);
        if (sw != last_sw[i]) {
            last_sw[i] = sw;
            dispatch_hold((uint8_t)(CONFIG_KEYS + i), &cfg->enc_sw[i], sw);
        }

        /* Rotation. Absolute positions diffed into a clamped pending count. */
        int32_t pos = encoder_position((uint8_t)i);
        pending[i] += pos - last_pos[i];
        last_pos[i] = pos;
        if (pending[i] > ENC_PENDING_MAX) {
            pending[i] = ENC_PENDING_MAX;
        } else if (pending[i] < -ENC_PENDING_MAX) {
            pending[i] = -ENC_PENDING_MAX;
        }

        /* At most one detent per call: the queues downstream are shallow, and
         * the loop comes back around in microseconds. */
        if (pending[i] > 0) {
            if (dispatch_rotation(&cfg->enc_cw[i])) {
                pending[i]--;
            }
        } else if (pending[i] < 0) {
            if (dispatch_rotation(&cfg->enc_ccw[i])) {
                pending[i]++;
            }
        }
    }

    macro_tick();
}

bool actions_macro_active(void) {
    return player.active;
}

uint32_t actions_macros_dropped(void) {
    return macros_dropped;
}
