#include "console.h"

#include "actions.h"
#include "board_pins.h"
#include "config.h"
#include "encoder.h"
#include "events.h"
#include "hid.h"
#include "matrix.h"
#include "midi.h"

#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/stdio.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#include <stdio.h>

static bool was_connected;

static void print_banner(void) {
    uint32_t dropped = events_dropped();

    printf("\n");
    printf("detent %s -- 4x4 matrix + 2x EC11\n", PICO_PROGRAM_VERSION_STRING);
    printf("cols GPIO%d-%d, rows GPIO%d-%d, enc0 GPIO%d/%d/%d, enc1 GPIO%d/%d/%d\n",
           COL0_PIN, COL3_PIN, ROW0_PIN, ROW3_PIN,
           ENC0_A_PIN, ENC0_B_PIN, ENC0_SW_PIN,
           ENC1_A_PIN, ENC1_B_PIN, ENC1_SW_PIN);
    if (dropped) {
        printf("(%lu events dropped while disconnected)\n", (unsigned long)dropped);
    }
    printf("press '?' for commands\n\n");
}

static void print_help(void) {
    printf("commands:\n");
    printf("  ?  this help\n");
    printf("  s  current state (keys held, encoder positions)\n");
    printf("  d  dump the active config\n");
    printf("  m  cycle the mode (binding layer)\n");
    printf("  r  reset the device\n");
    printf("  b  reboot into BOOTSEL (USB mass storage) for reflashing\n");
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
        printf("enc%u: pos=%ld sw=%s\n", i, (long)encoder_position((uint8_t)i),
               encoder_switch((uint8_t)i) ? "down" : "up");
    }

    printf("macro: %s, %lu dropped; consumer: %lu dropped\n",
           actions_macro_active() ? "playing" : "idle",
           (unsigned long)actions_macros_dropped(),
           (unsigned long)hid_consumer_dropped());
    printf("midi: %s, %lu dropped\n",
           midi_mounted() ? "mounted" : "not mounted",
           (unsigned long)midi_dropped());
}

/* Renders one action_t cell. Formatting lives here because console.c is the
 * only file allowed to print -- actions.c and hid.c sit in the scan path. */
static void print_action(const action_t *a) {
    switch (a->type) {
    case ACTION_NONE:
        printf("none");
        break;
    case ACTION_KEY:
        printf("key   mod=%02x kc=%02x", a->arg8, a->arg16);
        break;
    case ACTION_CONSUMER:
        printf("cons  usage=%04x", a->arg16);
        break;
    case ACTION_MACRO:
        printf("macro slot=%u", a->arg8);
        break;
    case ACTION_MIDI_NOTE:
        printf("note  %u vel=%u", a->arg16, a->arg8);
        break;
    case ACTION_MIDI_CC:
        /* arg16 reads as a value on a held input and as a step on a detent;
         * the dump groups cells by input, so which one is never in doubt. */
        printf("cc    %u val/step=%u", a->arg8, a->arg16);
        break;
    case ACTION_MODE:
        if (a->arg8 == MODE_CYCLE) {
            printf("mode  cycle");
        } else {
            printf("mode  %u (%s)", a->arg8, mode_name(a->arg8));
        }
        break;
    default:
        printf("type=%u (unimplemented)", a->type);
        break;
    }
}

static void print_config(void) {
    const detent_config_t *cfg = config_active();

    printf("config: magic=%s v%u size=%u (built %u)\n",
           cfg->magic == CONFIG_MAGIC ? "ok" : "BAD",
           cfg->version, cfg->size, (unsigned)sizeof(detent_config_t));
    printf("  default mode %u, midi ch %u vel %u cc %s\n",
           cfg->default_mode, cfg->midi_channel + 1u, cfg->midi_velocity,
           cfg->midi_cc_relative ? "relative" : "absolute");

    for (uint m = 0; m < MODE_COUNT; m++) {
        printf("  mode %u (%s)%s\n", m, mode_name((uint8_t)m),
               m == actions_mode() ? "  <- active" : "");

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

static void handle_command(int c) {
    switch (c) {
    case '?':
    case 'h':
        print_help();
        break;
    case 's':
        print_state();
        break;
    case 'd':
        print_config();
        break;
    case 'm':
        /* Through actions_set_mode(), never by assignment: the switch has to
         * release whatever the outgoing layer was holding. */
        actions_set_mode(MODE_CYCLE);
        printf("mode: %u (%s)\n", actions_mode(), mode_name(actions_mode()));
        break;
    case 'b':
        reboot_to_bootsel();
        break;
    case 'r':
        reboot();
        break;
    case '\r':
    case '\n':
        break;
    default:
        printf("unknown command '%c' -- press '?' for help\n", (char)c);
        break;
    }
}

void console_init(void) {
    was_connected = false;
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

    int c = stdio_getchar_timeout_us(0);
    if (c != PICO_ERROR_TIMEOUT) {
        handle_command(c);
    }
}
