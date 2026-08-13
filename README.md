# detent

Firmware for `detent`, a custom 4x4 macro keypad with two rotary encoders,
built around an RP2040.

This is the bring-up firmware: it enumerates as a USB serial device, prints every
key and encoder event, and can reset itself over USB. HID macros and USB-MIDI
come later.

## Hardware

| Signal | GPIO |
|---|---|
| COL0-COL3 | 0, 1, 2, 3 |
| ROW0-ROW3 | 4, 5, 6, 7 |
| ENC0 A / B / SW | 8, 9, 10 |
| ENC1 A / B / SW | 11, 12, 13 |

RP2040 with a Winbond W25Q32JVSSIQ (4 MB) QSPI flash. The key matrix uses 1N4148W
diodes with the **cathode toward the row lines**, so columns are driven and rows
are sensed. Encoders are EC11-style, four quadrature counts per detent, with
active-low push switches.

All of this lives in two files: `boards/detent.h` (flash and platform, consumed by
the SDK) and `src/board_pins.h` (pins and scan timing).

## Layout

```
CMakeLists.txt          SDK import, board selection, the single firmware target
CMakePresets.json       dev / release, building into build/<preset>/
pico_sdk_import.cmake   verbatim from pico-sdk 2.3.0
boards/detent.h         board header: 4 MB flash, W25Q boot2, no LED, no UART
src/board_pins.h        pin map and timing constants
src/main.c              init and the rate-gated poll loop
src/matrix.{c,h}        column-drive matrix scan with per-key debounce
src/encoder.{c,h}       quadrature decode and switch debounce
src/events.{c,h}        event ring between the scanners and the console
src/console.{c,h}       USB CDC output and single-key commands
scripts/check.sh        configure + build both presets
ai/                     project knowledge (plan, tasks, learnings)
```

## Building

Needs `arm-none-eabi-gcc`, `cmake` >= 3.25, `ninja`, and network access on the
first configure. No `PICO_SDK_PATH` and no submodules: CMake fetches pico-sdk
2.3.0 into `.deps/` itself.

```sh
./scripts/check.sh          # both presets, plus a size report
# or just:
cmake --preset dev && cmake --build --preset dev
```

The first configure downloads roughly 330 MB (the SDK plus all its submodules)
and builds picotool from source. Expect several minutes, and one automatic
re-configure part way through — that is picotool's `picotoolForceReconfigure`
target working as designed.

Output: `build/dev/detent_fw.uf2`.

## Flashing

Hold BOOTSEL while plugging in (or send `b` on the console), then copy the UF2 to
the `RPI-RP2` drive that appears.

`picotool load` would be nicer, but the picotool the SDK builds for us is
configured with `PICOTOOL_NO_LIBUSB=1` and cannot talk to devices. Installing
picotool 2.3.0 separately (built with libusb) makes `picotool load` and
`picotool reboot -f -u` work; the build will then prefer your installed copy.

## Using the console

```sh
tio /dev/ttyACM0
```

Use `tio`, `picocom`, `minicom`, or `screen` — **not** `cat`, which does not
raise DTR. The firmware only prints while DTR is asserted, and buffers up to 64
events while nobody is attached (reporting the number dropped when you connect).

```
KEY  r1c2  DOWN   t=12483ms
KEY  r1c2  UP     t=12591ms
ENC0 +1  pos=7   t=13002ms
ENC1 SW DOWN   t=13440ms
```

Commands:

| key | effect |
|---|---|
| `?` | help |
| `s` | current state: keys held, encoder positions |
| `r` | reset the device |
| `b` | reboot into BOOTSEL for reflashing |

Reset also works without the console, via the SDK's built-in support: a
1200-baud touch on the port reboots into BOOTSEL, and `picotool reboot` works
against the vendor reset interface.
