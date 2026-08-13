/*
 * Board definition for "detent": RP2040 + W25Q32JVSSIQ (4 MB QSPI flash),
 * 4x4 diode key matrix on GPIO0-7, 2x EC11 rotary encoder on GPIO8-13.
 *
 * Selected by PICO_BOARD=detent; the top-level CMakeLists.txt adds this
 * directory to PICO_BOARD_HEADER_DIRS so the SDK finds it here rather than in
 * its own src/boards/include/boards.
 */

/* -----------------------------------------------------
 * NOTE: THIS HEADER IS ALSO INCLUDED BY ASSEMBLER SO
 *       SHOULD ONLY CONSIST OF PREPROCESSOR DIRECTIVES
 * ----------------------------------------------------- */

#ifndef _BOARDS_DETENT_H
#define _BOARDS_DETENT_H

pico_board_cmake_set(PICO_PLATFORM, rp2040)

/* For board detection from C code. */
#define DETENT

/* --- Flash: Winbond W25Q32JVSSIQ, 4 MB ---------------------------------- */

/*
 * boot2_w25q080.S covers the whole W25QxxJV family: 0xEB fast read quad I/O,
 * 0xA0 continuous-read mode bits, 8 address-ish clocks + 4 dummy cycles. Without
 * this the SDK falls back to boot2_generic_03h, which is a plain single-lane
 * 03h read -- it works, but XIP is several times slower.
 *
 * Caveat worth knowing: this boot2 sets the flash QE bit with a two-byte 01h
 * status write rather than 31h, which also clears any block protection bits.
 */
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1

#ifndef PICO_FLASH_SPI_CLKDIV
/*
 * clk_sys/2 = 62.5 MHz at the default 125 MHz sysclk, comfortably inside the
 * W25Q32JV's 133 MHz quad-I/O limit. boot2's own default is 4; every Winbond
 * board header in the SDK uses 2.
 */
#define PICO_FLASH_SPI_CLKDIV 2
#endif

/*
 * Both forms are mandatory and must agree -- the SDK's tools/check_board_header.py
 * enforces exactly that. The cmake form is the load-bearing one: it feeds
 * pico_standard_link's pico_flash_region.template.ld, so omitting it silently
 * links the image for the 2 MB default even though C code sees 4 MB.
 */
pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (4 * 1024 * 1024))
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (4 * 1024 * 1024)
#endif

#ifndef PICO_RP2040_B0_SUPPORTED
/* B1/B2 silicon only; drops the B0 errata workarounds. */
#define PICO_RP2040_B0_SUPPORTED 0
#endif

/*
 * --- Deliberately NOT defined -------------------------------------------
 *
 * PICO_DEFAULT_UART / _TX_PIN / _RX_PIN
 *     GPIO0/1 are COL0/COL1 on this board. Leaving PICO_DEFAULT_UART undefined
 *     leaves uart_default undefined, and stdio_uart.c is entirely
 *     #ifdef uart_default-guarded, so it compiles away to nothing.
 *     Do NOT "fix" this with #define PICO_DEFAULT_UART -1: hardware/uart.h does
 *     __CONCAT(uart, PICO_DEFAULT_UART), which token-pastes to "uart-1".
 *     The CMakeLists also calls pico_enable_stdio_uart(detent_fw 0), because
 *     pico_stdio links stdio_uart by default.
 *
 * PICO_DEFAULT_LED_PIN, PICO_USB_RESET_BOOTSEL_ACTIVITY_LED
 *     No LED on this board.
 *
 * PICO_DEFAULT_I2C*, PICO_DEFAULT_SPI*
 *     Unused.
 */

#endif
