# learnings

Facts that cost time to establish. Verified against pico-sdk 2.3.0 (`98a542c1`)
by reading its CMake and headers, unless marked otherwise.

## Build system

- **`PICO_SDK_FETCH_FROM_GIT_TAG` must be set explicitly.** `pico_sdk_import.cmake`
  silently defaults it to `master` when unset.
- **Fedora splits the ARM cross-compiler.** `arm-none-eabi-gcc-cs` has no C++
  compiler, and the SDK's toolchain file looks for `arm-none-eabi-g++`
  unconditionally during `CMakeDetermineSystem` — before any language is enabled,
  so dropping `CXX` from `project()` does not avoid it. Install
  `arm-none-eabi-gcc-cs-c++`. The failure also cascades into a bogus
  "unable to find a build program corresponding to Ninja" error; Ninja is fine.
- **Never set `toolchainFile` or `CMAKE_TOOLCHAIN_FILE` in a preset.**
  `cmake/pico_pre_load_toolchain.cmake` skips its own toolchain selection if
  either is already defined, and the build breaks.
- **Everything the SDK reads must precede `include(pico_sdk_import.cmake)`** —
  that include chains into `generic_board.cmake` and the toolchain preload, all
  before `project()`. Guard each `set()` with `if (NOT VAR)` so `-DVAR=` still wins.
- **SDK sources compile into our target** (the SDK uses INTERFACE `target_sources`),
  so they inherit our `CMAKE_C_STANDARD` and our warning flags. Two consequences:
  set `CMAKE_C_STANDARD 11` explicitly, because GCC 15 defaults C to `gnu23`; and
  keep warnings modest, because `-Wconversion`/`-Wundef`/`-Werror` would apply to
  TinyUSB and SDK code we do not own.
- **`pico_add_extra_outputs()` needs picotool** in SDK 2.x, which is fetched and
  built automatically. It builds with `PICOTOOL_NO_LIBUSB=1`, so it can make UF2s
  and inspect binaries but **cannot talk to a device**. It also drags in ~90
  mbedtls source files, and triggers one extra automatic re-configure
  (`picotoolForceReconfigure`) on the first build. That is by design.
- **TinyUSB debug logging is on by default in Debug builds.**
  `lib/tinyusb/hw/bsp/rp2040/family.cmake` sets `CFG_TUSB_DEBUG=1` when
  `CMAKE_BUILD_TYPE STREQUAL "Debug"`, and TinyUSB's `tu_printf` is plain `printf`
  unless `CFG_TUSB_DEBUG_PRINTF` is set. With CDC stdio that means the USB stack
  logs into the port it is servicing, re-entering `stdio_usb` from inside
  `tud_task()`. Pin it with `set(LOG 0)` before `pico_sdk_init()`.

## Board header

- **`PICO_FLASH_SIZE_BYTES` must appear twice**, as
  `pico_board_cmake_set_default(...)` *and* `#define`, and they must agree —
  `tools/check_board_header.py` enforces it. The cmake form is the load-bearing
  one: it generates `pico_flash_region.ld`. Omit it and the image links for the
  2 MB default while C code believes it has 4 MB. Verify with
  `cat build/dev/pico-sdk/src/rp2_common/pico_standard_link/pico_flash_region.ld`.
- **Do not write `#define PICO_DEFAULT_UART -1` to disable the default UART.**
  `hardware/uart.h` does `__CONCAT(uart, PICO_DEFAULT_UART)`, which token-pastes to
  `uart-1`. Just leave it undefined: `stdio_uart.c` is entirely
  `#ifdef uart_default`-guarded. Also call `pico_enable_stdio_uart(<target> 0)`,
  because `pico_stdio` links stdio_uart by default.
- `boot2_w25q080` is the right stage 2 for the whole W25QxxJV family. Confirm what
  actually got linked with `picotool info -a <uf2>` — it reports `boot2_name`.

## USB and reset

- **The reset macros were renamed in 2.3.0**, into `pico/usb_reset_config.h`:
  `PICO_STDIO_USB_ENABLE_RESET_VIA_VENDOR_INTERFACE` is now
  `PICO_ENABLE_USB_RESET_VIA_VENDOR_INTERFACE`, and so on. The old spellings still
  work as fallbacks. All of them default to enabled, so plain
  `pico_enable_stdio_usb` already gives 1200-baud-touch and `picotool reboot`.
- **`stdio_usb_connected()` reports DTR**, not cable presence — `cat /dev/ttyACM0`
  never raises it, so nothing appears. Use `tio`/`picocom`/`minicom`, or build with
  `PICO_STDIO_USB_CONNECTION_WITHOUT_DTR=1`.
- `PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS` defaults to 0 (never wait). Negative
  means wait forever.
- `stdio_usb_out_chars` returns immediately when disconnected, but blocks up to
  `PICO_STDIO_USB_STDOUT_TIMEOUT_US` (500 ms) when a connected host stops draining.
  Hence the event ring, and hence no `printf` in interrupt context — `stdio.c`
  takes a blocking mutex and calls `tud_task()` inline.

## Hardware notes

- Diode cathodes face the rows, so columns must be the driven side. Unselected
  columns are driven low rather than left floating: safe, because their diodes are
  reverse-biased.
- The slow edge in the matrix is a **row falling**, discharged only by the internal
  pull-down (50-80 kohm) into ~25 pF, so tau ~= 2 us. `MATRIX_SETTLE_US 20` is a
  10x margin. **Calculated, not measured** — if keys stick or ghost, raise it.
- EC11 encoders rest at either 00 or 11 depending on the variant, so
  `encoder_init()` latches whatever state exists at boot and calls it zero. The
  phase then cannot drift, and no rest-state table is needed.

## Still unverified (check on hardware)

- Whether the W25Q32JVSS**IQ** ships with the QE bit already set. boot2 sets it if
  not, so it should work either way, but confirm XIP speed on first bring-up.
- The 20 us matrix settle time (see above).
