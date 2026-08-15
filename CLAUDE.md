# CLAUDE.md

## What this is

Firmware for `detent`: a custom 4x4 macro keypad with two rotary encoders on an
RP2040, intended to end up as a USB HID macro pad and MIDI controller. What
exists today is a usable macro pad whose behavior is a pure function of one
serializable config struct — keycodes, consumer usages and macros — still
compile-time initialized. The CDC console reports input events, dumps the
config, and can reset the device.

## Project knowledge (read these)

- `ai/plan.md` — what this milestone is and why each build decision was made
- `ai/roadmap.md` — the staged plan from here to a configurable board + desktop app
- `ai/tasks.md` — what is done and what is next
- `ai/learnings.md` — SDK and hardware facts that cost time to establish; read
  before touching the build system

## Build

```sh
./scripts/check.sh                          # both presets + size report
cmake --preset dev && cmake --build --preset dev
```

First configure downloads ~330 MB into `.deps/` and builds picotool; it also
re-configures itself once (picotool's `picotoolForceReconfigure`, by design).
Artifact: `build/dev/detent_fw.uf2`.

There is no `PICO_SDK_PATH` here and there are no submodules — `CMakeLists.txt`
fetches pico-sdk 2.3.0 via `pico_sdk_import.cmake`.

## Run

Flash: hold BOOTSEL (or send `b` on the console) and copy the UF2 to `RPI-RP2`.
The SDK-built picotool has `PICOTOOL_NO_LIBUSB=1` and cannot talk to devices.

Console: `tio /dev/ttyACM0`, or PuTTY on Windows (it asserts DTR by default).
Not `cat` — the firmware gates output on DTR, which `cat` does not raise. Note
the board does not reach WSL2 without usbipd-win, and never open the port at 1200
baud unless you want BOOTSEL. Commands: `?` help, `s` state, `r` reset, `b` BOOTSEL.

## Architecture

Single core, single `for(;;)` loop in `src/main.c` with two rate gates, no
interrupts and no timers:

- `encoder_poll()` every 250 us — fast enough that a hard flick cannot outrun it
- `matrix_scan()` every 1 ms
- `actions_task()` every iteration — input edges looked up in the config and
  turned into HID intent, plus one step of the macro player, never prints
- `hid_task()` every iteration — one report, diffed against the last the host
  accepted, paced by the IN endpoint, never prints
- `console_task()` every iteration

Scanners never print. They push into a 64-entry ring (`src/events.c`) that
`console_task()` drains, because `stdio_usb_out_chars` can block for up to 500 ms
when a connected host stops reading. That is also why nothing runs in interrupt
context: `printf` from an IRQ would deadlock on the stdio mutex.

The one IRQ in play is SDK-owned: `pico_stdio_usb` services `tud_task()` from a
low-priority interrupt. *Our* code still never runs in interrupt context.

Hardware description lives in exactly two places: `boards/detent.h` (flash,
platform — consumed by the SDK before `project()`) and `src/board_pins.h` (pins,
timing). USB identity lives in `src/usb_descriptors.c` (descriptors) and
`src/detent_tusb_config.h` (TinyUSB config).

Behavior lives in `src/config.c` — one table, and the only file to edit to
change what a key does. `src/config.h` defines the struct and is also the flash
format (step 5) and the protocol payload (step 6): keep it free of SDK includes,
POD, naturally aligned, and under 4096 bytes, and let the `static_assert`s at
the bottom catch anything that moves. `src/hid.c` is transport only — no policy,
and the only file that calls TinyUSB.

## Conventions

- C11, snake_case, 4-space indent, `#ifndef DETENT_<FILE>_H` guards.
- Comments carry the *why*, especially anything that looks arbitrary: settle
  delays, poll rates, and every non-obvious CMake or board-header line should say
  what breaks without it.
- Explicit source lists in `CMakeLists.txt`, never globs.
- `-Wall -Wextra -Wshadow`, no `-Werror`: SDK and TinyUSB sources compile into
  our target and inherit our flags.
- Commit messages: single line, no Co-Authored-By trailer.
