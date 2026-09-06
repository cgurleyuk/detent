#include "console.h"

#include "actions.h"
#include "board_pins.h"
#include "config.h"
#include "encoder.h"
#include "events.h"
#include "hid.h"
#include "matrix.h"
#include "midi.h"
#include "proto.h"
#include "storage.h"

#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/stdio.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#include <stdio.h>
#include <string.h>

static bool was_connected;

/*
 * The slot the console last told anyone about, so that a profile switch coming
 * from a key press is visible rather than silent. Polled rather than pushed:
 * actions.c is not a producer for the event ring (see actions.h), and a
 * one-byte compare per iteration is cheaper than making it one.
 */
static uint8_t reported_slot;

static void print_banner(void) {
    uint32_t dropped = events_dropped();

    printf("\n");
    printf("detent %s -- " BOARD_NAME ", 4x4 matrix + 2x EC11%s\n",
           PICO_PROGRAM_VERSION_STRING,
           BOARD_HAS_ENC_SW ? "" : " (switchless)");
#if BOARD_HAS_ENC_SW
    printf("cols GPIO%d-%d, rows GPIO%d-%d, enc0 GPIO%d/%d/%d, enc1 GPIO%d/%d/%d\n",
           COL0_PIN, COL3_PIN, ROW0_PIN, ROW3_PIN,
           ENC0_A_PIN, ENC0_B_PIN, ENC0_SW_PIN,
           ENC1_A_PIN, ENC1_B_PIN, ENC1_SW_PIN);
#else
    printf("cols GPIO%d-%d, rows GPIO%d-%d, enc0 GPIO%d/%d, enc1 GPIO%d/%d\n",
           COL0_PIN, COL3_PIN, ROW0_PIN, ROW3_PIN,
           ENC0_A_PIN, ENC0_B_PIN, ENC1_A_PIN, ENC1_B_PIN);
#endif
    if (dropped) {
        printf("(%lu events dropped while disconnected)\n", (unsigned long)dropped);
    }
    printf("type '?' then Enter for commands\n\n");
}

static void print_help(void) {
    printf("commands (Enter-terminated):\n");
    printf("  ?         this help\n");
    printf("  s         current state (keys held, encoder positions)\n");
    printf("  d [n]     dump the active config, or what slot n holds\n");
    printf("  m         cycle the mode (binding layer)\n");
    printf("  r         reset the device\n");
    printf("  b         reboot into BOOTSEL (USB mass storage) for reflashing\n");
    printf("profiles:\n");
    printf("  slots     list the flash slots\n");
    printf("  save [n]  write the active config to slot n (default: the active slot)\n");
    printf("  load <n>  load slot n\n");
    printf("  use <n>   load slot n and make it the one that boots\n");
    printf("  name <n> <text>  label slot n\n");
    printf("  erase <n> erase slot n\n");
    printf("  defaults  restore the compiled defaults (RAM only, nothing written)\n");
    printf("editing (changes are live; 'save' to persist):\n");
    printf("  set mode <0..%u> | ch <1..16> | vel <0..127> | ccrel <0|1>\n", MODE_COUNT - 1);
    printf("  bind <mode> <input> <spec>\n");
    printf("    input: rNcN, kN, eNcw, eNccw, eNsw\n");
#if !BOARD_HAS_ENC_SW
    printf("           (eNsw is config only -- " BOARD_NAME " has no shaft switches)\n");
#endif
    printf("    spec:  none | key [mods] <keycode> | cons <usage> | macro <slot>\n");
    printf("           note <note> [vel] | cc <cc> <val|step> | mode <n|cycle>\n");
    printf("           slot <n|next|prev>  (loads a profile; boot slot unchanged)\n");
    printf("    numbers are decimal, or hex with an explicit 0x (0x1e, not 1e)\n");
    printf("    'd' prints specs in exactly this form, so a dumped cell can be\n");
    printf("    pasted after 'bind <mode> <input>'\n");
    printf("    e.g.  bind 0 r0c0 key 0x1e      (r0c0 types \"1\" in mode 0)\n");
}

/* Labels for the binding layers. Cosmetic -- a mode is just an index, and
 * nothing in the firmware branches on which one is active. */
static const char *mode_name(uint8_t m) {
    static const char *const names[MODE_COUNT] = { "hid", "midi" };
    return m < MODE_COUNT ? names[m] : "?";
}

static void print_state(void) {
    uint16_t keys = matrix_state();

    printf("mode: %u (%s)\n", actions_mode(), mode_name(actions_mode()));

    printf("keys:");
    if (!keys) {
        printf(" none");
    } else {
        for (uint i = 0; i < MATRIX_ROWS * MATRIX_COLS; i++) {
            if (keys & (1u << i)) {
                printf(" r%uc%u", i / MATRIX_COLS, i % MATRIX_COLS);
            }
        }
    }
    printf("\n");

    for (uint i = 0; i < ENC_COUNT; i++) {
#if BOARD_HAS_ENC_SW
        printf("enc%u: pos=%ld sw=%s\n", i, (long)encoder_position((uint8_t)i),
               encoder_switch((uint8_t)i) ? "down" : "up");
#else
        printf("enc%u: pos=%ld\n", i, (long)encoder_position((uint8_t)i));
#endif
    }

    printf("macro: %s, %lu dropped; consumer: %lu dropped\n",
           actions_macro_active() ? "playing" : "idle",
           (unsigned long)actions_macros_dropped(),
           (unsigned long)hid_consumer_dropped());
    printf("midi: %s, %lu dropped\n",
           midi_mounted() ? "mounted" : "not mounted",
           (unsigned long)midi_dropped());

    /* The only window onto the wire from this end. `dropped` non-zero means a
     * host sent faster than it waited for answers. */
    static const char *const xfer[] = { "idle", "reading", "writing", "staged" };
    uint8_t st = proto_state();
    printf("proto: %s, %lu frames, %lu dropped, last status 0x%02x\n",
           st < count_of(xfer) ? xfer[st] : "?",
           (unsigned long)proto_received(), (unsigned long)proto_dropped(),
           proto_last_status());
}

/*
 * Renders one action_t cell. Formatting lives here because console.c is the
 * only file allowed to print -- actions.c and hid.c sit in the scan path.
 *
 * Hex is 0x-prefixed on purpose: this is the vocabulary `bind` parses, and a
 * bare `1e` would be rejected there as ambiguous. What `d` prints, `bind`
 * accepts.
 */
static void print_action(const action_t *a) {
    switch (a->type) {
    case ACTION_NONE:
        printf("none");
        break;
    case ACTION_KEY:
        printf("key   0x%02x 0x%02x", a->arg8, a->arg16);
        break;
    case ACTION_CONSUMER:
        printf("cons  0x%04x", a->arg16);
        break;
    case ACTION_MACRO:
        printf("macro %u", a->arg8);
        break;
    case ACTION_MIDI_NOTE:
        printf("note  %u %u", a->arg16, a->arg8);
        break;
    case ACTION_MIDI_CC:
        /* arg16 reads as a value on a held input and as a step on a detent;
         * the dump groups cells by input, so which one is never in doubt --
         * and labelling it would stop the line being valid `bind` input. */
        printf("cc    %u %u", a->arg8, a->arg16);
        break;
    case ACTION_MODE:
        /* The layer header already names each mode, so no parenthetical here:
         * everything after the input name must stay typeable as a spec. */
        if (a->arg8 == MODE_CYCLE) {
            printf("mode  cycle");
        } else {
            printf("mode  %u", a->arg8);
        }
        break;
    case ACTION_SLOT:
        if (a->arg8 == SLOT_NEXT) {
            printf("slot  next");
        } else if (a->arg8 == SLOT_PREV) {
            printf("slot  prev");
        } else {
            printf("slot  %u", a->arg8);
        }
        break;
    default:
        printf("type=%u (unimplemented)", a->type);
        break;
    }
}

/* CONFIG_SLOT_NONE means the compiled defaults, which is what a fresh device
 * and a device with unreadable flash both look like. */
static void print_slot_ref(uint8_t slot) {
    if (slot == CONFIG_SLOT_NONE) {
        printf("defaults");
    } else {
        printf("slot %u", slot);
    }
}

/*
 * `cfg` rather than always config_active(), so `d <n>` can show what a slot
 * holds without loading it over what the board is running -- storage_slot_peek()
 * reads it where it lies in flash. `from` is what to say it came from, which a
 * config in flash cannot answer for itself.
 */
static void print_config(const detent_config_t *cfg, uint8_t from, bool live) {
    printf("config: magic=%s v%u size=%u (built %u), from ",
           cfg->magic == CONFIG_MAGIC ? "ok" : "BAD",
           cfg->version, cfg->size, (unsigned)sizeof(detent_config_t));
    print_slot_ref(from);
    if (!live) {
        printf(" (stored; not loaded)");
    }
    printf("\n");
    printf("  default mode %u, midi ch %u vel %u cc %s\n",
           cfg->default_mode, cfg->midi_channel + 1u, cfg->midi_velocity,
           cfg->midi_cc_relative ? "relative" : "absolute");

    for (uint m = 0; m < MODE_COUNT; m++) {
        printf("  mode %u (%s)%s\n", m, mode_name((uint8_t)m),
               (live && m == actions_mode()) ? "  <- active" : "");

        for (uint i = 0; i < CONFIG_KEYS; i++) {
            printf("    r%uc%u  ", i / MATRIX_COLS, i % MATRIX_COLS);
            print_action(&cfg->key[m][i]);
            printf("\n");
        }

        for (uint i = 0; i < ENC_COUNT; i++) {
            printf("    enc%u cw  ", i);
            print_action(&cfg->enc_cw[m][i]);
            printf("\n    enc%u ccw ", i);
            print_action(&cfg->enc_ccw[m][i]);
            printf("\n    enc%u sw  ", i);
            print_action(&cfg->enc_sw[m][i]);
            printf("\n");
        }
    }

    printf("  macros:");
    bool any = false;
    for (uint s = 0; s < MACRO_SLOTS; s++) {
        uint n = 0;
        while (n < MACRO_STEPS && cfg->macro[s][n].op != MACRO_END) {
            n++;
        }
        if (n) {
            printf(" %u:%u steps", s, n);
            any = true;
        }
    }
    printf("%s\n", any ? "" : " none");
}

static void print_event(const event_t *e) {
    switch (e->type) {
    case EV_KEY_DOWN:
    case EV_KEY_UP:
        printf("KEY  r%uc%u  %s   t=%lums\n",
               e->id / MATRIX_COLS, e->id % MATRIX_COLS,
               e->type == EV_KEY_DOWN ? "DOWN" : "UP  ",
               (unsigned long)e->timestamp_ms);
        break;
    case EV_ENC_CW:
    case EV_ENC_CCW:
        printf("ENC%u %s  pos=%ld   t=%lums\n",
               e->id, e->type == EV_ENC_CW ? "+1" : "-1",
               (long)e->value, (unsigned long)e->timestamp_ms);
        break;
    case EV_ENC_SW_DOWN:
    case EV_ENC_SW_UP:
        printf("ENC%u SW %s   t=%lums\n",
               e->id, e->type == EV_ENC_SW_DOWN ? "DOWN" : "UP  ",
               (unsigned long)e->timestamp_ms);
        break;
    default:
        break;
    }
}

/*
 * Both reboot paths tear down an enumerated USB device, so flush and give the
 * host a moment to collect the last line first. 100 ms is what the SDK's own
 * vendor reset interface uses (PICO_USB_RESET_RESET_TO_FLASH_DELAY_MS).
 */
static void reboot_to_bootsel(void) {
    printf("rebooting into BOOTSEL...\n");
    stdio_flush();
    sleep_ms(100);
    reset_usb_boot(0, 0);
}

static void reboot(void) {
    printf("resetting...\n");
    stdio_flush();
    sleep_ms(100);
    watchdog_reboot(0, 0, 0);
    while (true) {
        tight_loop_contents();
    }
}

/* --- Profile slots -------------------------------------------------------- */

static void print_slots(void) {
    if (!storage_available()) {
        printf("storage: unavailable -- the firmware image reaches into the "
               "config region, so nothing can be written\n");
        return;
    }

    storage_dir_t dir;
    bool have_dir = storage_read_dir(&dir);
    uint8_t boot = have_dir ? dir.boot_slot : 0;

    printf("slots: boot %u%s, active ", boot, have_dir ? "" : " (no directory)");
    print_slot_ref(config_slot());
    printf("   (* boots, < active)\n");

    for (uint i = 0; i < STORAGE_SLOTS; i++) {
        storage_header_t h;
        printf("  %u %c%c ", i, i == boot ? '*' : ' ',
               i == config_slot() ? '<' : ' ');
        if (storage_slot_info((uint8_t)i, &h)) {
            printf("%u bytes, seq %lu", h.payload_size, (unsigned long)h.seq);
        } else {
            /* Empty and corrupt are one state on purpose: both fall back to the
             * compiled defaults, so there is nothing for a user to do
             * differently about them. */
            printf("empty");
        }
        if (have_dir && dir.name[i][0]) {
            printf("  \"%.*s\"", STORAGE_NAME_LEN, dir.name[i]);
        }
        printf("\n");
    }
}

static bool ready_to_write(void) {
    if (!storage_available()) {
        printf("storage unavailable -- the firmware image reaches into the "
               "config region\n");
        return false;
    }
    if (!actions_input_idle()) {
        printf("busy -- release every key and let the macro finish first\n");
        return false;
    }
    return true;
}

/*
 * Nothing may print during the stall -- stdio_usb_out_chars can block for half
 * a second, and with interrupts off nothing would drain the CDC port anyway --
 * so the "working on it" line goes out and is flushed *before* the erase
 * starts, and the verdict follows once XIP is back.
 */
static void begin_write(const char *what, uint8_t slot) {
    printf("%s slot %u...\n", what, slot);
    stdio_flush();
}

static void end_write(bool ok) {
    printf(ok ? "ok\n" : "failed\n");
}

/* --- Argument parsing ----------------------------------------------------- */

/*
 * Decimal, or hex with an explicit 0x. The whole token must be consumed, so
 * "5x" is an error rather than a 5.
 *
 * Deliberately not strtoul with base 0: that treats a leading zero as octal,
 * which turns `08` into an error and `010` into 8 -- both indefensible in a
 * field where the natural thing to paste is a two-digit keycode. Bare hex is
 * still rejected because `10` cannot mean both 10 and 16; print_action() emits
 * the 0x so nothing has to be guessed.
 */
static bool parse_u32(const char *s, uint32_t max, uint32_t *out) {
    if (!s || !*s) {
        return false;
    }

    uint32_t base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
        if (!*s) {
            return false;
        }
    }

    uint32_t v = 0;
    for (const char *p = s; *p; p++) {
        uint32_t d;
        if (*p >= '0' && *p <= '9') {
            d = (uint32_t)(*p - '0');
        } else if (base == 16 && *p >= 'a' && *p <= 'f') {
            d = (uint32_t)(*p - 'a') + 10u;
        } else if (base == 16 && *p >= 'A' && *p <= 'F') {
            d = (uint32_t)(*p - 'A') + 10u;
        } else {
            return false;
        }
        if (v > (0xFFFFFFFFu - d) / base) {
            return false;
        }
        v = v * base + d;
    }

    if (v > max) {
        return false;
    }
    *out = v;
    return true;
}

/* Same, but says which argument was wrong and what would have been right.
 * "bad spec" on its own is not a diagnostic. */
static bool arg_u32(const char *what, const char *s, uint32_t max, uint32_t *out) {
    if (parse_u32(s, max, out)) {
        return true;
    }
    printf("bad %s '%s' -- want 0..%lu, decimal or 0x-prefixed hex\n", what, s,
           (unsigned long)max);
    return false;
}

static bool parse_slot(const char *s, uint8_t *out) {
    uint32_t v;
    if (!parse_u32(s, STORAGE_SLOTS - 1u, &v)) {
        printf("slot must be 0..%u\n", STORAGE_SLOTS - 1u);
        return false;
    }
    *out = (uint8_t)v;
    return true;
}

/* Decimal run, advancing *p past it. Hand-rolled rather than sscanf: the input
 * names are a tiny grammar and pulling in newlib's scanf for them would cost
 * more image than the whole console. */
static bool take_uint(const char **p, unsigned *out) {
    const char *s = *p;
    if (*s < '0' || *s > '9') {
        return false;
    }
    unsigned v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (unsigned)(*s - '0');
        s++;
    }
    *p = s;
    *out = v;
    return true;
}

/* Resolves an input name to the cell it binds, in the given mode's layer.
 * rNcN and kN are the same key by two spellings: rNcN matches the dump and the
 * silkscreen, kN matches the config table's flat index. */
static action_t *bind_target(uint8_t m, const char *name) {
    detent_config_t *cfg = config_mutable();
    const char *p = name;
    unsigned a, b;

    if (*p == 'r') {
        p++;
        if (!take_uint(&p, &a) || *p++ != 'c' || !take_uint(&p, &b) || *p) {
            return NULL;
        }
        if (a >= MATRIX_ROWS || b >= MATRIX_COLS) {
            return NULL;
        }
        return &cfg->key[m][a * MATRIX_COLS + b];
    }
    if (*p == 'k') {
        p++;
        if (!take_uint(&p, &a) || *p || a >= CONFIG_KEYS) {
            return NULL;
        }
        return &cfg->key[m][a];
    }
    if (*p == 'e') {
        p++;
        if (!take_uint(&p, &a) || a >= ENC_COUNT) {
            return NULL;
        }
        if (!strcmp(p, "cw")) {
            return &cfg->enc_cw[m][a];
        }
        if (!strcmp(p, "ccw")) {
            return &cfg->enc_ccw[m][a];
        }
        if (!strcmp(p, "sw")) {
            return &cfg->enc_sw[m][a];
        }
    }
    return NULL;
}

/* Complains about the shape of a spec rather than its values, and names the
 * form that was expected. */
static bool spec_arity(const char *form) {
    printf("usage: %s\n", form);
    return false;
}

/*
 * One action_t from `n` tokens. Mirrors enum action_type one for one, and
 * mirrors print_action()'s vocabulary and number format, so a line of `d`
 * output can be typed straight back in.
 */
static bool parse_action(char **tok, uint n, action_t *out) {
    uint32_t a = 0, b = 0;

    if (!strcmp(tok[0], "none")) {
        if (n != 1) {
            return spec_arity("none");
        }
        *out = (action_t){ .type = ACTION_NONE };
        return true;
    }
    if (!strcmp(tok[0], "key")) {
        /* One argument is the keycode alone; two are modifiers then keycode, in
         * the order the dump prints them. */
        if (n == 2) {
            if (!arg_u32("keycode", tok[1], 0xFFu, &b)) {
                return false;
            }
        } else if (n == 3) {
            if (!arg_u32("modifiers", tok[1], 0xFFu, &a) ||
                !arg_u32("keycode", tok[2], 0xFFu, &b)) {
                return false;
            }
        } else {
            return spec_arity("key <keycode>   or   key <modifiers> <keycode>");
        }
        *out = (action_t){ .type = ACTION_KEY, .arg8 = (uint8_t)a, .arg16 = (uint16_t)b };
        return true;
    }
    if (!strcmp(tok[0], "cons")) {
        if (n != 2) {
            return spec_arity("cons <usage>");
        }
        if (!arg_u32("usage", tok[1], 0xFFFFu, &a)) {
            return false;
        }
        *out = (action_t){ .type = ACTION_CONSUMER, .arg16 = (uint16_t)a };
        return true;
    }
    if (!strcmp(tok[0], "macro")) {
        if (n != 2) {
            return spec_arity("macro <slot>");
        }
        if (!arg_u32("macro slot", tok[1], MACRO_SLOTS - 1u, &a)) {
            return false;
        }
        *out = (action_t){ .type = ACTION_MACRO, .arg8 = (uint8_t)a };
        return true;
    }
    if (!strcmp(tok[0], "note")) {
        /* Velocity is optional and 0 means "use the config's midi_velocity",
         * which is the same convention the action itself carries. */
        if (n < 2 || n > 3) {
            return spec_arity("note <note> [velocity]");
        }
        if (!arg_u32("note", tok[1], 127, &a)) {
            return false;
        }
        if (n == 3 && !arg_u32("velocity", tok[2], 127, &b)) {
            return false;
        }
        *out = (action_t){ .type = ACTION_MIDI_NOTE, .arg8 = (uint8_t)b, .arg16 = (uint16_t)a };
        return true;
    }
    if (!strcmp(tok[0], "cc")) {
        if (n != 3) {
            return spec_arity("cc <cc> <value on a key, step on a detent>");
        }
        if (!arg_u32("cc number", tok[1], 127, &a) ||
            !arg_u32("cc value", tok[2], 127, &b)) {
            return false;
        }
        *out = (action_t){ .type = ACTION_MIDI_CC, .arg8 = (uint8_t)a, .arg16 = (uint16_t)b };
        return true;
    }
    if (!strcmp(tok[0], "mode")) {
        if (n != 2) {
            return spec_arity("mode <n|cycle>");
        }
        if (!strcmp(tok[1], "cycle")) {
            *out = (action_t){ .type = ACTION_MODE, .arg8 = MODE_CYCLE };
            return true;
        }
        if (!arg_u32("mode", tok[1], MODE_COUNT - 1u, &a)) {
            return false;
        }
        *out = (action_t){ .type = ACTION_MODE, .arg8 = (uint8_t)a };
        return true;
    }
    if (!strcmp(tok[0], "slot")) {
        if (n != 2) {
            return spec_arity("slot <n|next|prev>");
        }
        /* Both sentinel words before the number, the way `mode cycle` is: they
         * are 0xFE and 0xFF, which arg_u32's STORAGE_SLOTS-1 bound would
         * reject. Not parse_slot() either -- its message names only the numeric
         * half of the grammar. */
        if (!strcmp(tok[1], "next")) {
            *out = (action_t){ .type = ACTION_SLOT, .arg8 = SLOT_NEXT };
            return true;
        }
        if (!strcmp(tok[1], "prev")) {
            *out = (action_t){ .type = ACTION_SLOT, .arg8 = SLOT_PREV };
            return true;
        }
        if (!arg_u32("slot", tok[1], STORAGE_SLOTS - 1u, &a)) {
            return false;
        }
        *out = (action_t){ .type = ACTION_SLOT, .arg8 = (uint8_t)a };
        return true;
    }

    printf("unknown action '%s' -- none, key, cons, macro, note, cc, mode, "
           "slot\n", tok[0]);
    return false;
}

/* --- Commands ------------------------------------------------------------- */

/*
 * `d` dumps what the board is running; `d <n>` dumps what slot n holds, without
 * touching either the live config or the active slot. Bare `d` keeps its exact
 * output, because the dump has to stay a re-typable picture of the running
 * config and `bind` has to keep parsing every line of it back.
 */
static void cmd_dump(char **tok, uint n) {
    if (n < 2) {
        print_config(config_active(), config_slot(), true);
        return;
    }

    uint8_t slot;
    if (!parse_slot(tok[1], &slot)) {
        return;
    }
    const detent_config_t *cfg = storage_slot_peek(slot);
    if (!cfg) {
        /* Empty and corrupt are one state everywhere else in this tree, so
         * they read as one here too. */
        printf("slot %u holds nothing this firmware can use\n", slot);
        return;
    }
    print_config(cfg, slot, false);
}

static void cmd_save(char **tok, uint n) {
    uint8_t slot;
    if (n >= 2) {
        if (!parse_slot(tok[1], &slot)) {
            return;
        }
    } else if (config_slot() == CONFIG_SLOT_NONE) {
        printf("no active slot -- say which one: 'save <slot>'\n");
        return;
    } else {
        slot = config_slot();
    }
    if (!ready_to_write()) {
        return;
    }
    begin_write("saving to", slot);
    end_write(config_save(slot));
}

static void cmd_load(char **tok, uint n) {
    uint8_t slot;
    if (n < 2 || !parse_slot(tok[1], &slot)) {
        if (n < 2) {
            printf("usage: load <slot>\n");
        }
        return;
    }
    if (!config_load(slot)) {
        printf("slot %u holds nothing this firmware can use -- active config "
               "unchanged\n", slot);
        return;
    }
    printf("loaded slot %u; mode %u (%s)\n", slot, actions_mode(),
           mode_name(actions_mode()));
}

static void cmd_use(char **tok, uint n) {
    uint8_t slot;
    if (n < 2 || !parse_slot(tok[1], &slot)) {
        if (n < 2) {
            printf("usage: use <slot>\n");
        }
        return;
    }
    if (!ready_to_write()) {
        return;
    }
    begin_write("switching to", slot);
    end_write(config_use(slot));
}

static void cmd_erase(char **tok, uint n) {
    uint8_t slot;
    if (n < 2 || !parse_slot(tok[1], &slot)) {
        if (n < 2) {
            printf("usage: erase <slot>\n");
        }
        return;
    }
    if (!ready_to_write()) {
        return;
    }
    begin_write("erasing", slot);
    end_write(storage_erase_slot(slot));
}

static void cmd_name(char **tok, uint n) {
    uint8_t slot;
    if (n < 3) {
        printf("usage: name <slot> <text>   (one word, %u chars max)\n",
               STORAGE_NAME_LEN - 1u);
        return;
    }
    if (!parse_slot(tok[1], &slot) || !ready_to_write()) {
        return;
    }
    begin_write("naming", slot);
    end_write(storage_set_name(slot, tok[2]));
}

static void cmd_set(char **tok, uint n) {
    if (n < 3) {
        printf("usage: set <mode|ch|vel|ccrel> <value>\n");
        return;
    }

    detent_config_t *cfg = config_mutable();
    uint32_t v;

    if (!strcmp(tok[1], "mode")) {
        if (!parse_u32(tok[2], MODE_COUNT - 1u, &v)) {
            printf("mode must be 0..%u\n", MODE_COUNT - 1u);
            return;
        }
        cfg->default_mode = (uint8_t)v;
    } else if (!strcmp(tok[1], "ch")) {
        /* 1..16 in, 0..15 stored: the config is the wire value, the console
         * speaks the number printed on every DAW's channel selector. */
        if (!parse_u32(tok[2], 16, &v) || v < 1) {
            printf("channel must be 1..16\n");
            return;
        }
        cfg->midi_channel = (uint8_t)(v - 1u);
    } else if (!strcmp(tok[1], "vel")) {
        if (!parse_u32(tok[2], 127, &v)) {
            printf("velocity must be 0..127\n");
            return;
        }
        cfg->midi_velocity = (uint8_t)v;
    } else if (!strcmp(tok[1], "ccrel")) {
        if (!parse_u32(tok[2], 1, &v)) {
            printf("ccrel must be 0 (absolute) or 1 (relative)\n");
            return;
        }
        cfg->midi_cc_relative = (uint8_t)v;
    } else {
        printf("unknown setting '%s'\n", tok[1]);
        return;
    }

    config_changed();
    printf("set (live, not saved -- 'save' to persist)\n");
}

static void cmd_bind(char **tok, uint n) {
    uint32_t m;
    if (n < 4 || !parse_u32(tok[1], MODE_COUNT - 1u, &m)) {
        printf("usage: bind <mode 0..%u> <input> <spec>\n", MODE_COUNT - 1u);
        return;
    }

    action_t *cell = bind_target((uint8_t)m, tok[2]);
    if (!cell) {
        printf("unknown input '%s' -- rNcN, kN, eNcw, eNccw, eNsw\n", tok[2]);
        return;
    }

    /* parse_action() has already said what was wrong with it. */
    action_t a;
    if (!parse_action(&tok[3], n - 3u, &a)) {
        return;
    }

    *cell = a;
    config_changed();
    printf("mode %u %s = ", (unsigned)m, tok[2]);
    print_action(&a);
    printf("   (live, not saved)\n");
}

/* --- Command line --------------------------------------------------------- */

/* Long enough for the widest command ("bind 0 r0c0 key 0 0x1e"), short enough
 * to sit on the stack of whatever calls in. */
#define CMD_MAX 64
#define CMD_TOKENS 6

static char cmd_buf[CMD_MAX];
static uint cmd_len;

static void handle_line(char *line) {
    char *tok[CMD_TOKENS];
    uint n = 0;

    char *p = line;
    while (n < CMD_TOKENS) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (!*p) {
            break;
        }
        tok[n++] = p;
        while (*p && *p != ' ' && *p != '\t') {
            p++;
        }
        if (*p) {
            *p++ = '\0';
        }
    }
    if (!n) {
        return;
    }

    const char *c = tok[0];

    /* The one-letter commands predate the arguments and are kept verbatim; the
     * only change is that they now need Enter like everything else. */
    if (!strcmp(c, "?") || !strcmp(c, "h")) {
        print_help();
    } else if (!strcmp(c, "s")) {
        print_state();
    } else if (!strcmp(c, "d")) {
        cmd_dump(tok, n);
    } else if (!strcmp(c, "m")) {
        /* Through actions_set_mode(), never by assignment: the switch has to
         * release whatever the outgoing layer was holding. */
        actions_set_mode(MODE_CYCLE);
        printf("mode: %u (%s)\n", actions_mode(), mode_name(actions_mode()));
    } else if (!strcmp(c, "b")) {
        reboot_to_bootsel();
    } else if (!strcmp(c, "r")) {
        reboot();
    } else if (!strcmp(c, "slots")) {
        print_slots();
    } else if (!strcmp(c, "save")) {
        cmd_save(tok, n);
    } else if (!strcmp(c, "load")) {
        cmd_load(tok, n);
    } else if (!strcmp(c, "use")) {
        cmd_use(tok, n);
    } else if (!strcmp(c, "erase")) {
        cmd_erase(tok, n);
    } else if (!strcmp(c, "name")) {
        cmd_name(tok, n);
    } else if (!strcmp(c, "defaults")) {
        config_defaults();
        printf("compiled defaults restored (live, not saved)\n");
    } else if (!strcmp(c, "set")) {
        cmd_set(tok, n);
    } else if (!strcmp(c, "bind")) {
        cmd_bind(tok, n);
    } else {
        printf("unknown command '%s' -- '?' for help\n", c);
    }

    /* `load`, `use` and `defaults` announce their own move in their own words.
     * Resyncing here keeps console_task() from saying it a second time. */
    reported_slot = config_slot();
}

/*
 * One typed character. Echoed here because nothing else does: tio and picocom
 * both leave local echo off, so without this the line is invisible as it is
 * typed.
 */
static void line_char(int c) {
    if (c == '\r' || c == '\n') {
        printf("\n");
        cmd_buf[cmd_len] = '\0';
        cmd_len = 0;
        handle_line(cmd_buf);
        return;
    }
    if (c == '\b' || c == 0x7F) {
        if (cmd_len) {
            cmd_len--;
            printf("\b \b");
        }
        return;
    }
    if (c < 0x20 || c > 0x7E) {
        return; /* control codes and escape-sequence debris */
    }
    if (cmd_len + 1u >= CMD_MAX) {
        return; /* full: drop the character rather than wrap into a command */
    }
    cmd_buf[cmd_len++] = (char)c;
    putchar(c);
}

void console_init(void) {
    was_connected = false;
    cmd_len = 0;
    reported_slot = config_slot();
}

void console_task(void) {
    /*
     * stdio_usb_connected() reports DTR, so this is an "a terminal has the port
     * open" edge, not a cable edge. Note that `cat /dev/ttyACM0` never raises
     * DTR -- use tio/picocom/minicom, or build with
     * PICO_STDIO_USB_CONNECTION_WITHOUT_DTR=1.
     */
    bool connected = stdio_usb_connected();
    if (connected && !was_connected) {
        print_banner();
        /* Whatever happened while nobody was listening is not news. Without
         * this, plugging a terminal in after a slot key was pressed would
         * report the switch as if it had just happened. */
        reported_slot = config_slot();
    }
    was_connected = connected;

    if (!connected) {
        /* Let events accumulate in the ring; the drop counter reports the loss
         * once someone connects. */
        return;
    }

    event_t e;
    while (events_pop(&e)) {
        print_event(&e);
    }

    /* After the events, so the key press that caused it reads first. */
    uint8_t slot_now = config_slot();
    if (slot_now != reported_slot) {
        reported_slot = slot_now;
        printf("slot -> ");
        print_slot_ref(slot_now);
        printf("; mode %u (%s)\n", actions_mode(), mode_name(actions_mode()));
    }

    /* One character per iteration. The loop comes back around in microseconds,
     * so a typist cannot outrun it, and a command that stalls (a flash write,
     * a reboot) does so with nothing else half-read. */
    int c = stdio_getchar_timeout_us(0);
    if (c != PICO_ERROR_TIMEOUT) {
        line_char(c);
    }
}
