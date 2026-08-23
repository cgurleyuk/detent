#include "actions.h"

#include "board_pins.h"
#include "config.h"
#include "encoder.h"
#include "hid.h"
#include "matrix.h"
#include "midi.h"

#include "pico/rand.h"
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

/* Held inputs: one per matrix key, plus one per encoder shaft switch. Same
 * numbering as hid.c's live slots.
 *
 * Sized for the switches whether or not this board has them (BOARD_HAS_ENC_SW).
 * The numbering is a contract with hid.c and midi.c, and it is worth more kept
 * identical across boards than it costs in the handful of bytes a switchless
 * board never touches. */
#define HELD_SLOTS (CONFIG_KEYS + ENC_COUNT)

typedef struct {
    uint8_t slot;
    macro_step_t inline_step; /* used only when slot == MACRO_SLOT_INLINE */
} invocation_t;

static uint8_t mode;

/*
 * What each held input was bound to *when it went down*.
 *
 * The release edge replays this rather than looking the input up again, because
 * the table underneath can change while a key is held: a mode flip today, and
 * the host rewriting the config in step 6. Re-reading would release something
 * the press never sent -- a stuck keycode, or worse a stuck note.
 */
static action_t held[HELD_SLOTS];

/*
 * The MIDI channel each held input used on its press edge, latched for the same
 * reason the binding is: config_active()->midi_channel can move while a key is
 * down (`set ch`, a slot load, the host applying a config), and a release that
 * read it fresh would send its Note Off or its CC 0 on a channel the press never
 * touched. midi.c already stores a channel per sounding note, so this only
 * matters for CC -- but it is one byte per input and it makes the latch total.
 */
static uint8_t held_ch[HELD_SLOTS];

static uint16_t last_keys;
static int32_t last_pos[ENC_COUNT];
#if BOARD_HAS_ENC_SW
static bool last_sw[ENC_COUNT];
#endif
static int32_t pending[ENC_COUNT]; /* unserviced detents, CW positive */

/*
 * Where each CC currently sits, for absolute mode -- a detent steps this and
 * sends the result, because a plain 0..127 controller is what every DAW
 * understands without being told anything. It starts centered, and it is
 * firmware state rather than config: the DAW owns the real value, this is only
 * what we last sent it.
 */
static uint8_t cc_value[128];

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

/* --- Mode ----------------------------------------------------------------- */

/*
 * Everything the outgoing layer had going, dropped -- unconditionally, not just
 * for inputs we think are down. A key still physically held across the flip
 * produces no new edge, and its release will find a cleared latch and do
 * nothing, which is the point: it must not release under the new layer's
 * binding. Pending detents go too; they were counted against the old layer's
 * encoder actions.
 *
 * A held ACTION_MIDI_CC is the one thing that has to be replayed rather than
 * merely forgotten. midi_all_notes_off() covers notes because midi.c tracks
 * what is sounding, but nothing tracks a CC -- dispatch_hold() sends the value
 * on press and 0 on release, and clearing the latch first means that 0 is never
 * sent by anyone. The DAW's sustain pedal would stay down forever.
 */
static void release_all(void) {
    for (uint i = 0; i < HELD_SLOTS; i++) {
        if (held[i].type == ACTION_MIDI_CC) {
            (void)midi_cc(held_ch[i], held[i].arg8, 0);
        }
        hid_live_key((uint8_t)i, 0, 0, false);
        held[i] = (action_t){ .type = ACTION_NONE };
    }
    for (uint i = 0; i < ENC_COUNT; i++) {
        pending[i] = 0;
    }
    midi_all_notes_off();
}

void actions_set_mode(uint8_t next) {
    if (next == MODE_CYCLE) {
        next = (uint8_t)((mode + 1) % MODE_COUNT);
    }
    if (next >= MODE_COUNT || next == mode) {
        return;
    }
    mode = next;

    release_all();

    /* A running macro is left alone: macros are referenced by slot and are the
     * same program in either mode. */
}

uint8_t actions_mode(void) {
    return mode;
}

/* --- Dispatch ------------------------------------------------------------- */

/*
 * ACTION_SLOT, from either a key or a detent.
 *
 * Note what this does to the caller: config_load() memcpy's a whole config over
 * the buffer that config_active() hands out, so the `cfg` and `a` pointers held
 * further up actions_task() keep pointing somewhere valid but stop describing
 * what they described. Every read through them has already happened by the time
 * we get here -- input_edge() copies into held[] before dispatching, and arg8 is
 * evaluated as an argument below -- so nothing reads a stale view. What does
 * change is that any other edge in the same 1 ms scan is dispatched under the
 * incoming profile, which is the same thing ACTION_MODE already does to `mode`,
 * and is the honest answer: the new profile is in force from here.
 *
 * Failures are silent. Nothing in the scan path may print, and a key press has
 * no channel to report on anyway.
 */
static void load_slot(uint8_t arg8) {
    if (arg8 == SLOT_NEXT) {
        (void)config_step_slot(+1);
    } else if (arg8 == SLOT_PREV) {
        (void)config_step_slot(-1);
    } else {
        (void)config_load(arg8);
    }
}

/*
 * A held input (matrix key or encoder shaft switch), on either edge.
 * `live_slot` is the key index, or CONFIG_KEYS + n for encoder n's switch.
 * `ch` is the MIDI channel latched on the press edge -- see held_ch[].
 */
static void dispatch_hold(uint8_t live_slot, const action_t *a, bool down, uint8_t ch) {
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
    case ACTION_MODE:
        if (down) {
            actions_set_mode(a->arg8);
        }
        break;
    case ACTION_SLOT:
        if (down) {
            load_slot(a->arg8);
        }
        break;
    case ACTION_MIDI_NOTE: {
        uint8_t vel = a->arg8 ? a->arg8 : config_active()->midi_velocity;
        (void)midi_note(ch, (uint8_t)a->arg16, vel, down);
        break;
    }
    case ACTION_MIDI_CC:
        /* Value on press, 0 on release: a held CC is a momentary switch, which
         * is what a sustain pedal wants and what a DAW's "learn" expects. */
        (void)midi_cc(ch, a->arg8, down ? (uint8_t)a->arg16 : 0);
        break;
    default:
        /* ACTION_NONE, and anything a newer host wrote that we do not know. */
        break;
    }
}

/* One detent's worth of CC. `dir` is +1 clockwise, -1 counter-clockwise; the
 * config carries only the step size, so an inverted encoder is a swap of the cw
 * and ccw cells rather than a signed number. */
static bool dispatch_cc_step(const detent_config_t *cfg, const action_t *a, int dir) {
    uint8_t cc = a->arg8 & 0x7Fu;
    int step = a->arg16 ? (int)a->arg16 : 1;
    if (step > 63) {
        step = 63; /* the largest delta a relative message can carry */
    }

    if (cfg->midi_cc_relative) {
        /*
         * Relative, binary offset: 64 means no change, so 0x41 is +1 and 0x3F
         * is -1. No value is kept here at all -- the DAW owns it, which is the
         * point of relative mode on an endless knob.
         *
         * Named precisely because DAWs offer three incompatible relative
         * flavors and will happily decode the wrong one: this is "Relative
         * (Bin. Offset)", not "2's Comp." (0x7F = -1) and not "Signed Bit".
         */
        return midi_cc(cfg->midi_channel, cc, (uint8_t)(64 + dir * step));
    }

    int next = (int)cc_value[cc] + dir * step;
    if (next < 0) {
        next = 0;
    } else if (next > 127) {
        next = 127;
    }
    if (!midi_cc(cfg->midi_channel, cc, (uint8_t)next)) {
        return false; /* leave the detent pending; the value has not moved */
    }
    cc_value[cc] = (uint8_t)next;
    return true;
}

/*
 * One edge of a held input. Latches the binding on the way down and replays the
 * latched copy on the way up, so the two halves always agree even if the config
 * changed in between.
 */
static void input_edge(uint8_t slot, const action_t *bound, bool down) {
    if (down) {
        held[slot] = *bound;
        held_ch[slot] = config_active()->midi_channel;
        dispatch_hold(slot, bound, true, held_ch[slot]);
        return;
    }

    action_t was = held[slot];
    held[slot] = (action_t){ .type = ACTION_NONE };
    dispatch_hold(slot, &was, false, held_ch[slot]);
}

/* One encoder detent, `dir` being +1 clockwise and -1 counter-clockwise.
 * Returns false when the target queue was full, leaving the detent pending so
 * the next call retries it. */
static bool dispatch_rotation(const action_t *a, int dir) {
    switch (a->type) {
    case ACTION_CONSUMER:
        return hid_consumer_tap(a->arg16);
    case ACTION_KEY:
        return macro_enqueue_tap(a->arg8, a->arg16);
    case ACTION_MACRO:
        return macro_enqueue_slot(a->arg8);
    case ACTION_MIDI_CC:
        return dispatch_cc_step(config_active(), a, dir);
    case ACTION_MIDI_NOTE: {
        /* A detent has no release edge, so the note is a blip: on, then
         * straight off. The off is never refused (midi.c keeps headroom for
         * it), so a queued on always gets its pair. */
        const detent_config_t *cfg = config_active();
        uint8_t vel = a->arg8 ? a->arg8 : cfg->midi_velocity;
        if (!midi_note(cfg->midi_channel, (uint8_t)a->arg16, vel, true)) {
            return false;
        }
        (void)midi_note(cfg->midi_channel, (uint8_t)a->arg16, 0, false);
        return true;
    }
    case ACTION_MODE:
        actions_set_mode(a->arg8);
        return true;
    case ACTION_SLOT:
        /* True unconditionally, even when no slot was loadable: there is no
         * queue to retry against, and the pending re-test in actions_task()
         * relies on a consumed detent here. */
        load_slot(a->arg8);
        return true;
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
    case MACRO_DELAY: {
        uint32_t ms = s->arg16;
        /* Not merely `if (s->arg16b)`: config_validate() guarantees a non-zero
         * upper bound is above the lower one, but the compiled defaults never
         * go through it, and an inverted pair would underflow the span into a
         * multi-hour wait. Same posture as the unknown-op arm below. */
        if (s->arg16b > s->arg16) {
            /*
             * Uniform in [arg16, arg16b], drawn here rather than once per
             * macro so that firing the same key twice does not wait the same
             * twice. The modulo bias over a span of at most 10001 values is
             * under one part in 400k, which nothing a human can time will see,
             * so no rejection sampling.
             */
            ms += get_rand_32() % ((uint32_t)s->arg16b - s->arg16 + 1u);
        }
        player.resume_at = make_timeout_time_ms(ms);
        player.step++;
        break;
    }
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

/* --- Config reload -------------------------------------------------------- */

/*
 * The config underneath us just changed -- a slot was loaded, the defaults were
 * restored, or the console (step 6: the host) edited a cell.
 *
 * The latch in held[] already protects a held key from a table that moves under
 * it, but the macro player does not have that property: macro_program() hands
 * back a pointer *into* the live config and the player walks it across many
 * main-loop iterations. A reload mid-play would swap the steps out underneath
 * it, so the player is stopped rather than trusted. macro_finish() is what
 * makes that safe to do at any step -- it drops the macro layer wholesale, so a
 * modifier pressed by step 3 of an aborted macro cannot survive.
 */
void actions_config_changed(void) {
    release_all();

    if (player.active) {
        macro_finish();
    }
    q_head = 0;
    q_tail = 0;

    /*
     * Preserved, not re-seeded. default_mode is the layer the board *boots*
     * into, not the layer every reload snaps back to: a profile switch from a
     * key must not drop the player out of the MIDI layer mid-set, and once that
     * is true for ACTION_SLOT there is no argument for `load`, `defaults` or a
     * host APPLY behaving differently.
     *
     * Clamped rather than trusted, because a config from another build could
     * name a layer this one does not have. Nothing is held at this point, so
     * this is the one place assigning to `mode` outside actions_set_mode() is
     * honest.
     */
    if (mode >= MODE_COUNT) {
        mode = MODE_HID;
    }
}

/* --- Task ----------------------------------------------------------------- */

void actions_init(void) {
    const detent_config_t *cfg = config_active();

    mode = cfg->default_mode < MODE_COUNT ? cfg->default_mode : MODE_HID;
    for (uint i = 0; i < HELD_SLOTS; i++) {
        held[i] = (action_t){ .type = ACTION_NONE };
        held_ch[i] = cfg->midi_channel;
    }

    /* Centered, the conventional resting point for an absolute CC the firmware
     * has never sent a value for. */
    for (uint i = 0; i < sizeof(cc_value); i++) {
        cc_value[i] = 64;
    }

    last_keys = 0;
    q_head = 0;
    q_tail = 0;
    macros_dropped = 0;

    player.active = false;
    player.resume_at = nil_time;

    for (uint i = 0; i < ENC_COUNT; i++) {
        last_pos[i] = encoder_position((uint8_t)i);
#if BOARD_HAS_ENC_SW
        last_sw[i] = encoder_switch((uint8_t)i);
#endif
        pending[i] = 0;
    }

    /* pico_rand seeds itself from the ROSC on the first call, which is tens of
     * microseconds. Spend them here rather than inside a playing macro, where
     * the player is trying to hit a 1 ms report interval. */
    (void)get_rand_32();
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
                input_edge((uint8_t)i, &cfg->key[mode][i], (keys & bit) != 0);
            }
        }
        last_keys = keys;
    }

    for (uint i = 0; i < ENC_COUNT; i++) {
#if BOARD_HAS_ENC_SW
        /* Shaft switch: a held input, so the same path as a matrix key. */
        bool sw = encoder_switch((uint8_t)i);
        if (sw != last_sw[i]) {
            last_sw[i] = sw;
            input_edge((uint8_t)(CONFIG_KEYS + i), &cfg->enc_sw[mode][i], sw);
        }
#endif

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
        /* The re-test after dispatch is not redundant: a detent bound to
         * ACTION_MODE clears every pending count as part of the switch, and
         * decrementing afterwards would leave -1 here -- one phantom detent in
         * the opposite direction, dispatched into the layer we just entered. */
        if (pending[i] > 0) {
            if (dispatch_rotation(&cfg->enc_cw[mode][i], +1) && pending[i] > 0) {
                pending[i]--;
            }
        } else if (pending[i] < 0) {
            if (dispatch_rotation(&cfg->enc_ccw[mode][i], -1) && pending[i] < 0) {
                pending[i]++;
            }
        }
    }

    macro_tick();
}

bool actions_macro_active(void) {
    return player.active;
}

bool actions_input_idle(void) {
    if (matrix_state() || player.active) {
        return false;
    }
#if BOARD_HAS_ENC_SW
    for (uint i = 0; i < ENC_COUNT; i++) {
        if (encoder_switch((uint8_t)i)) {
            return false;
        }
    }
#endif
    return true;
}

uint32_t actions_macros_dropped(void) {
    return macros_dropped;
}
