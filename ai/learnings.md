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

## Composite device (custom descriptors)

- **The custom-descriptor seam is compile definitions, not linking `tinyusb_device`.**
  `PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0` + `CFG_TUSB_CONFIG_FILE="..."` keeps
  `pico_stdio_usb` owning `tusb_init()`, the IRQ-driven `tud_task()` and both
  reset paths. Linking `tinyusb_device` instead defines `LIB_TINYUSB_DEVICE`,
  which zeroes `PICO_STDIO_USB_ENABLE_TINYUSB_INIT`, `..._IRQ_BACKGROUND_TASK`
  and every `PICO_ENABLE_USB_RESET_*` default — "application owns everything"
  mode. `hid_device.c` is compiled into the target regardless (via
  `tinyusb_device_base`); `CFG_TUD_HID 1` is all it takes to activate it.
- **`CFG_TUSB_CONFIG_FILE` replaces the SDK's `tusb_config.h`, never augments it** —
  the replacement must be complete, but must NOT define `CFG_TUSB_OS` /
  `CFG_TUSB_MCU` / `CFG_TUSB_DEBUG`, which arrive as compile definitions from
  TinyUSB's `family.cmake`. And it needs the legacy `CFG_TUSB_RHPORT0_MODE
  (OPT_MODE_DEVICE)` spelling, not just `CFG_TUD_ENABLED`: `stdio_usb.c` calls
  the argument-less `tusb_init()`, whose compatibility shim static_asserts on
  `CFG_TUSB_RHPORT0_MODE`.
- **`PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF` silently defaults to 2** when
  `LIB_TINYUSB_DEVICE` is undefined (`pico/usb_reset_config.h`). It tells
  Windows which interface gets WinUSB; if it drifts from the actual reset
  interface number, WinUSB binds to whatever sits there (here: the HID
  keyboard) — broken on Windows only, Linux looks fine. Pin it in CMake and
  static_assert it against the descriptor table. Paired rule: `bcdUSB` must be
  0x0210 iff the MS OS 2.0 BOS descriptor is enabled, 0x0200 otherwise —
  either mismatch breaks Windows enumeration.
- **stdio_usb is hardwired to CDC instance 0** (the single-port `tud_cdc_*`
  aliases), and TinyUSB numbers instances in descriptor order — the console CDC
  must stay the first CDC function forever.
- **`pico_usb_reset` owns four callbacks**: `tud_cdc_line_coding_cb` (1200-baud
  touch), `tud_descriptor_bos_cb`, `tud_vendor_control_xfer_cb` (MS OS 2.0),
  `usbd_app_driver_get_cb` (reset class driver). Defining any of them in
  application code silently breaks a reset path. Related: `CFG_TUD_VENDOR` must
  stay 0, because TinyUSB's vendor class also defines
  `tud_vendor_control_xfer_cb`.
- Windows caches a composite device's interface layout per VID/PID. After
  changing the interface set under the same 0x2E8A:0x000A, a machine that saw
  the old layout may need its stale device entries uninstalled (Device Manager,
  show hidden devices) before it enumerates cleanly.

## HID send side

- **TinyUSB calls from the main loop must mask IRQs.** `pico_stdio_usb` runs
  `tud_task()` from a low-priority IRQ behind `stdio_usb_mutex` — which is
  `static` in `stdio_usb.c`, so application code cannot take it. Our send path
  (`tud_hid_report` → `usbd_edpt_claim`) and the CDC driver inside `tud_task()`
  both lock TinyUSB's `_usbd_mutex` (a real mutex: `OSAL_MUTEX_REQUIRED` is 1
  under `OPT_OS_PICO`). If the IRQ preempts the main loop mid-claim, it blocks
  forever on a mutex owned by the thread it interrupted. Hence `hid_send()`
  wraps ready-check + report in `save_and_disable_interrupts()`.
- **`tud_hid_report_complete_cb` runs inside `tud_task()`** — IRQ context here —
  so it cannot be used for pacing without breaking the no-interrupt-context
  rule. Poll `tud_hid_ready()` instead: it is `tud_mounted() && !tud_suspended()
  && IN endpoint free`, one gate for everything, and the endpoint-busy half
  paces sends to the 1 ms bInterval with no timer.
- **Consumer control is one 16-bit usage per report** (`TUD_HID_REPORT_DESC_CONSUMER`:
  report count 1, size 16). A volume detent costs two reports: the usage
  (0x00E9 increment / 0x00EA decrement), then 0x0000 as release. At 1 ms per
  report that drains ~500 detents/s — a flicked 20-detent EC11 peaks around 200.
- **Macros and the report diff.** The keyboard report is state-diffed against
  the last one the endpoint *accepted*, so two state changes made between sends
  coalesce into one — a macro that taps `t`, releases, and taps `t` again inside
  a single 1 ms interval reaches the host as one keypress, or none. Hence the
  macro player advances a step only when `hid_idle()` (composed report == last
  accepted, consumer queue empty, no release owed). That gate doubles as the
  player's clock: it is false until the endpoint takes the report, so steps run
  at the `bInterval` with no timer. A corollary for step 6: any future injected
  input has to go through the same gate, not straight into the report.
- **A duplicate usage in one keyboard report is malformed.** With two layers
  (held keys and a running macro) the same keycode can legitimately arrive from
  both, so `compose()` de-duplicates.
- **Remote wakeup would need a descriptor change**: our `TUD_CONFIG_DESCRIPTOR`
  passes attribute 0, so `TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP` is not advertised
  and `tud_remote_wakeup()` would be refused. While suspended, `tud_hid_ready()`
  is simply false and reports wait; a key press cannot wake the host.

## USB MIDI

Verified by reading `lib/tinyusb/src/device/usbd.h` and `class/midi/midi_device.c`
in the same 2.3.0 tree.

- **`TUD_MIDI_DESCRIPTOR` emits two interfaces and no IAD** — AudioControl at
  `_itfnum`, MIDIStreaming at `_itfnum + 1`, 88 bytes, two bulk endpoints (Audio
  v1.0 endpoint descriptors are 9 bytes, not 7). Unlike CDC there is no IAD to
  group them: the only thing tying them together is the AC header's
  `baInterfaceNr`, hardcoded to `(_itfnum) + 1`. So the pair must stay adjacent
  and MIDI must stay the *last* function — anything inserted between them splits
  the function on Windows while Linux still looks fine.
- **Appending MIDI keeps the reset interface number**, which is why it went at
  4/5 rather than anywhere tidier: `PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF` is
  pinned to 3 in CMake and asserted against the descriptor table.
- **`CFG_TUD_MIDI 1` is all it takes to activate the driver.** `midi_device.c`
  is already compiled into the target through `tinyusb_device_base`, exactly like
  `hid_device.c`.
- **`tud_midi_packet_write()` is atomic, `tud_midi_stream_write()` is not.** The
  packet form checks the TX FIFO has 4 bytes free and returns false otherwise
  (`midi_device.c:359`); the stream form builds messages byte-wise and can
  consume part of one, leaving the remainder in driver-internal state. For
  queue-and-retry senders, use the packet form and build the 4-byte packet
  yourself: `[cable << 4 | CIN, status, data1, data2]`, where the CIN for a
  channel voice message is just its status nibble.
- **`tud_midi_packet_read()` is what re-arms the OUT endpoint** (it calls
  `_prep_out_transaction`), so a device that never reads will NAK forever once
  the 64-byte RX FIFO fills. Drain and discard even with no MIDI-in feature.
  It is self-terminating — false when fewer than 4 bytes are queued — so
  `tud_midi_available()` is not needed to bound the loop.
- **The same IRQ-masking rule as HID applies** to every one of these calls: they
  claim endpoints under TinyUSB's `_usbd_mutex`, which the background
  `tud_task()` IRQ also takes.
- **Relative CC has three incompatible flavors** and a DAW will decode whichever
  one it was told: binary offset (0x41 = +1, 0x3F = -1), two's complement
  (0x7F = -1), and signed bit. This firmware sends binary offset. Absolute CC
  needs no such agreement, which is why it is the default.

## Config layout

`detent_config_t` (`src/config.h`) is simultaneously the runtime model, the
future flash image and the future protocol payload, so it is written to
serialization rules rather than convenience ones.

- **`config.h` must stay free of SDK and TinyUSB includes.** A host tool has to
  compile it verbatim; `config.c` is where `tusb.h` and the keycode constants
  live.
- **No `__attribute__((packed))`.** On Cortex-M0+ a packed member compiles to
  byte-wise loads, and taking its address is not safe — both bad for something a
  flash write and a `memcpy`-based protocol pass around. Natural alignment plus
  `static_assert` on `sizeof`/`offsetof` gives the same guarantee with none of
  the cost. Also no bitfields, and no enum-typed members: an enum's underlying
  type is implementation-defined.
- **Little-endian is assumed, not byte-swapped.** RP2040 is LE and so is every
  host this will talk to; the protocol inherits the assumption.
- **The layout asserts are the test for the file.** There is no host test suite,
  so `static_assert(sizeof(detent_config_t) == 2264)` plus the `offsetof`s are
  what catch a field that silently moved.
- **It must stay under 4096 bytes** — one RP2040 flash sector, so step 5 is a
  single erase + program with room for a header and CRC. Fixed-size macro slots
  are what keep it there (2264 bytes today, with two binding layers).
- **Layout changes are free only until step 5.** Version 2 (the mode dimension
  and the settings block) moved every offset after `key[]` and cost nothing,
  because nothing had ever been persisted. After flash lands, the same change is
  a migration — so anything structural should happen before it.
- **Grow it through `reserved`**, which is zeroed, so an old image reads new
  fields as "off". Bump `CONFIG_VERSION` only when an existing field changes
  meaning; appending does not need it.
- **`MACRO_END` and `ACTION_NONE` are both 0** so erased flash and a zeroed
  buffer are valid, inert config rather than something to special-case.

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
