# detent

Firmware for `detent`, a custom 4x4 macro keypad with two rotary encoders,
built around an RP2040.

The firmware is a composite USB device: CDC console, HID keyboard, and USB-MIDI.
Everything it does is described by one serializable config struct: per-input
actions (keycode, consumer usage, macro, MIDI note, MIDI CC, or mode switch) in
two binding layers, plus 16 macro slots. Today that config is compile-time —
`src/config.c` is the single table you edit — but it is already laid out to
become the flash image and the wire format for host-side configuration.

Out of the box, in mode 0 (HID): keys `r0c0`-`r3c2` type `0`-`e`, `r3c3` fires a
macro that types "detent", encoder 0 is a volume knob, encoder 1 skips tracks,
and encoder 0's shaft switch mutes. In mode 1 (MIDI): the keys play a chromatic
run from C3, the encoders drive CC 16 and CC 17, and encoder 0's switch is a
sustain pedal. Encoder 1's switch flips between the two, as does `m` on the
console. Flash persistence and the host protocol come with the next roadmap
steps.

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
CMakeLists.txt          SDK import, board selection, firmware target, USB seam
CMakePresets.json       dev / release, building into build/<preset>/
pico_sdk_import.cmake   verbatim from pico-sdk 2.3.0
boards/detent.h         board header: 4 MB flash, W25Q boot2, no LED, no UART
src/board_pins.h        pin map and timing constants
src/main.c              init and the rate-gated poll loop
src/matrix.{c,h}        column-drive matrix scan with per-key debounce
src/encoder.{c,h}       quadrature decode and switch debounce
src/events.{c,h}        event ring between the scanners and the console
src/console.{c,h}       USB CDC output and single-key commands
src/config.h            the config struct: wire/flash layout, with layout asserts
src/config.c            the default config -- the one table you edit
src/actions.{c,h}       config -> intent: input edges, modes, the macro player
src/hid.{c,h}           HID transport: composed report, consumer queue, sending
src/midi.{c,h}          USB-MIDI transport: message queue, sounding-note tracking
src/usb_descriptors.c   composite USB descriptors: CDC + HID + reset + MIDI
src/detent_tusb_config.h  TinyUSB feature config (via CFG_TUSB_CONFIG_FILE)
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
the `RPI-RP2` drive that appears. From WSL that drive is a Windows volume, so:

```sh
cp build/dev/detent_fw.uf2 /mnt/d/     # whichever letter RPI-RP2 gets
```

`picotool load` would be nicer, but the picotool the SDK builds for us is
configured with `PICOTOOL_NO_LIBUSB=1` and cannot talk to devices. Installing
picotool 2.3.0 separately (built with libusb) makes `picotool load` and
`picotool reboot -f -u` work; the build will then prefer your installed copy.

## Using the console

The firmware only prints while **DTR is asserted**, and buffers up to 64 events
while nobody is attached (reporting the number dropped when you connect). That
gating is deliberate: without it, an enumerated-but-unopened port would stall
every write for 500 ms waiting on a host that is not reading.

**Windows (PuTTY).** Works out of the box — PuTTY sets `DTR_CONTROL_ENABLE` by
default, which many other Windows terminals do not. Find the port in Device
Manager under "Ports (COM & LPT)", then:

- Connection type: **Serial**
- Serial line: `COM3` (whatever yours is), Speed: `115200`
- Connection → Serial → Flow control: **None** or XON/XOFF, **not DSR/DTR**
  (DSR/DTR turns DTR into a handshake line and the console stays silent)

**Never set the speed to 1200.** That is the SDK's magic baud rate: opening the
port at 1200 reboots the board into BOOTSEL. Handy on purpose, baffling by accident.

Typed characters are not echoed — the commands below still work, you just will
not see the keys you press.

**Linux.**

```sh
tio /dev/ttyACM0
```

`picocom`, `minicom`, and `screen` are fine too — but **not** `cat`, which never
raises DTR.

**WSL.** USB devices do not reach WSL2 without
[usbipd-win](https://github.com/dorssel/usbipd-win) (`usbipd attach --wsl
--busid <id>`), so the board will not appear as `/dev/ttyACM0` in your dev shell
by default. Building in WSL and running PuTTY on the Windows side is the path of
least resistance.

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
| `s` | current state: mode, keys held, encoder positions and switches, drop counters |
| `d` | dump the active config: every action in both modes, plus macro slot lengths |
| `m` | cycle the mode (binding layer) — the board has no LED, so this is the indicator |
| `r` | reset the device |
| `b` | reboot into BOOTSEL for reflashing |

Reset also works without the console, via the SDK's built-in support: a
1200-baud touch on the port reboots into BOOTSEL, and `picotool reboot` works
against the vendor reset interface.
