#include "console.h"

#include "board_pins.h"
#include "encoder.h"
#include "events.h"
#include "matrix.h"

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
    printf("  r  reset the device\n");
    printf("  b  reboot into BOOTSEL (USB mass storage) for reflashing\n");
}

static void print_state(void) {
    uint16_t keys = matrix_state();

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
        printf("enc%u: pos=%ld\n", i, (long)encoder_position((uint8_t)i));
    }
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
