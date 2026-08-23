# detent

Firmware for `detent`, a custom 4x4 macro keypad with two rotary encoders,
built around an RP2040.

The firmware is a composite USB device: CDC console, HID keyboard, USB-MIDI, and
a second HID interface carrying a config protocol. Everything it does is
described by one serializable config struct: per-input actions (keycode,
consumer usage, macro, MIDI note, MIDI CC, or mode switch) in two binding
layers, plus 16 macro slots of 32 steps — press, release, tap, media key, and a
wait that can take a range and draw a fresh random delay from it every time the
macro plays. That config lives in flash, in four profile slots,
and can be edited and saved from the console *or* from the host over the
protocol — the same struct is the flash image and the wire payload.
`firmware/src/config.c` holds the compiled defaults a blank device falls back to.

Out of the box, in mode 0 (HID): keys `r0c0`-`r3c2` type `0`-`e`, encoder 0 is a
volume knob and encoder 1 skips tracks. In mode 1 (MIDI): the keys play a
chromatic run from C3 and the encoders drive CC 16 and CC 17. `r3c3` flips
between the two layers, in both layers, as does `m` on the console. Macro slot 0
still types "detent" but nothing fires it by default — bind it with
`bind 0 r0c0 macro 0`, or from the app.

There are two host-side clients for the config protocol: `app/`, a browser-based
configurator over WebHID, and `scripts/detent_proto.py`, the protocol's
reference implementation and permanent test harness. Neither hand-copies the
firmware's constants — both read `protocol/constants.json`, which is generated
from the headers themselves.

## Hardware

This is **detent rev A** (`BOARD_MODEL`).

| Signal | GPIO |
|---|---|
| COL0-COL3 | 0, 1, 2, 3 |
| ROW0-ROW3 | 4, 5, 6, 7 |
| ENC0 A / B | 8, 9 |
| ENC1 A / B | 11, 12 |

RP2040 with a Winbond W25Q32JVSSIQ (4 MB) QSPI flash. The key matrix uses 1N4148W
diodes with the **cathode toward the row lines**, so columns are driven and rows
are sensed. Encoders are EC11-footprint, four quadrature counts per detent.

**No shaft switches.** rev A is populated with switchless encoders and does not
route the switch pads, so GPIO 10 and 13 are unconnected and nothing on the
board is pressable except the 16 keys. `BOARD_HAS_ENC_SW` in
`firmware/src/board_pins.h` says so; the firmware does not scan for a switch,
the protocol reports it in `board_caps` (`PROTO_CAP_ENC_SW`), and the app draws
the encoders without a press row.

The config keeps its `enc_sw` binding table on every board regardless. Deleting
those 16 bytes would move every offset after them — the settings block, the
reserved bytes, the whole macro pool — which is a format bump and a migration,
paid to remove something a later board is likely to want back. So the cells
stay, the console still dumps and binds them, and a board that has the hardware
turns them back on by defining `BOARD_HAS_ENC_SW` to 1 and giving the pins back
their numbers.

All of this lives in two files: `firmware/boards/detent.h` (flash and platform,
consumed by the SDK) and `firmware/src/board_pins.h` (pins, scan timing, and
which board this is).

## Layout

The firmware lives under `firmware/`, so that the desktop configurator can sit
beside it in the same repo without the two trees colliding. `scripts/` stays at
the root because it drives both.

```
firmware/
  CMakeLists.txt        SDK import, board selection, firmware target, USB seam
  CMakePresets.json     dev / release, building into build/<preset>/
  pico_sdk_import.cmake verbatim from pico-sdk 2.3.0
  .deps/                fetched SDK and picotool, gitignored (~700 MB built)
  boards/detent.h       board header: 4 MB flash, W25Q boot2, no LED, no UART
  src/board_pins.h      pin map and timing constants
  src/main.c            init and the rate-gated poll loop
  src/matrix.{c,h}      column-drive matrix scan with per-key debounce
  src/encoder.{c,h}     quadrature decode and switch debounce
  src/events.{c,h}      event ring between the scanners and the console
  src/console.{c,h}     USB CDC output, line commands, and the config editors
  src/config.h          the config struct: wire/flash layout, with layout asserts
  src/config.c          the compiled defaults, and where the active config comes from
  src/storage.{c,h}     flash profile slots: on-flash format, CRC, erase/program
  src/actions.{c,h}     config -> intent: input edges, modes, the macro player
  src/hid.{c,h}         HID transport: composed report, consumer queue, sending
  src/midi.{c,h}        USB-MIDI transport: message queue, sounding-note tracking
  src/rawhid.{c,h}      protocol transport: 64-byte frames in and out
  src/proto.h           the config protocol: wire format, verbs, statuses
  src/proto.c           what a frame means: the state machine and the verbs
  src/usb_descriptors.c composite descriptors: CDC + HID + reset + MIDI + config
  src/usb_ids.h         VID/PID, interface numbers, config usage page
  src/detent_tusb_config.h  TinyUSB feature config (via CFG_TUSB_CONFIG_FILE)
protocol/
  gen_constants.c       prints the wire constants from the headers, as JSON
  constants.json        the generated result, committed, checked for drift
  README.md             why the constants are generated and not copied
app/
  src/proto/            the wire: frames, CRC, transport seam, client, mock device
  src/config/           the payload: cell access, bind grammar, validation, backup
  src/ui/               Svelte components
  src/state.svelte.ts   the session: connection, working copy, dirty tracking
  README.md             how to run it, and Svelte 5 in five minutes
scripts/check.sh        build both presets, check constants.json, test the app
scripts/gen_constants.sh  regenerate (or verify) constants.json
scripts/detent_proto.py host side of the config protocol, and its test harness
ai/                     project knowledge (plan, tasks, learnings)
```

## Building

Needs `arm-none-eabi-gcc`, `cmake` >= 3.25, `ninja`, and network access on the
first configure. No `PICO_SDK_PATH` and no submodules: CMake fetches pico-sdk
2.3.0 into `firmware/.deps/` itself.

```sh
./scripts/check.sh          # both presets, a size report, and the constants check
# or, from firmware/:
cmake --preset dev && cmake --build --preset dev
```

The presets live in `firmware/`, so a bare `cmake --preset` has to be run from
there; `scripts/check.sh` handles that itself and can be run from anywhere.

The first configure downloads roughly 330 MB (the SDK plus all its submodules)
and builds picotool from source. Expect several minutes, and one automatic
re-configure part way through — that is picotool's `picotoolForceReconfigure`
target working as designed.

Output: `firmware/build/dev/detent_fw.uf2`.

## Flashing

Hold BOOTSEL while plugging in (or send `b` on the console), then copy the UF2 to
the `RPI-RP2` drive that appears. From WSL that drive is a Windows volume, so:

```sh
cp firmware/build/dev/detent_fw.uf2 /mnt/d/   # whichever letter RPI-RP2 gets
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
ENC1 -1  pos=2   t=13440ms
```

Commands are terminated with Enter, and the console echoes what you type
(nothing local-echoes for it):

| command | effect |
|---|---|
| `?` | help |
| `s` | current state: mode, keys held, encoder positions, drop counters |
| `d` | dump the active config: every action in both modes, plus macro slot lengths |
| `m` | cycle the mode (binding layer) — the board has no LED, so this is the indicator |
| `r` | reset the device |
| `b` | reboot into BOOTSEL for reflashing |
| `slots` | list the four flash profile slots: which boots, which is active, sizes, names |
| `save [n]` | write the active config to slot `n` (default: the slot it came from) |
| `load <n>` | load slot `n` |
| `use <n>` | load slot `n` and make it the one that boots |
| `name <n> <text>` | label a slot |
| `erase <n>` | erase a slot |
| `defaults` | restore the compiled defaults — RAM only, nothing written |
| `set mode\|ch\|vel\|ccrel <v>` | edit the settings block |
| `bind <mode> <input> <spec>` | rebind one input |

Edits take effect immediately and are lost on power-cycle until `save`. Inputs
are named `rNcN`, `kN`, `eNcw`, `eNccw` or `eNsw` — `eNsw` is config only on a
board with no shaft switches, and the console binds it anyway so that `d` stays
a complete, re-typable picture of every byte. A spec is `none`,
`key [mods] <keycode>`, `cons <usage>`, `macro <slot>`, `note <note> [vel]`,
`cc <cc> <val|step>`, or `mode <n|cycle>`.

Numbers are decimal, or hex with an explicit `0x` — `0x1e`, never bare `1e`,
because `10` cannot mean both 10 and 16. `d` prints specs in exactly this form,
so a dumped cell can be pasted after `bind <mode> <input>`:

```
d                           # ...    r0c0  key   0x00 0x1e
bind 0 r0c0 key 0x1e        # row 0 col 0 types "1" in mode 0
bind 1 e0cw cc 16 2         # encoder 0 clockwise steps CC 16 by 2
set ch 5                    # MIDI channel 5
save 0
```

A write refuses while a key is held or a macro is playing: it stalls the device
for tens of milliseconds with interrupts off, which would strand a report
mid-flight.

Reset also works without the console, via the SDK's built-in support: a
1200-baud touch on the port reboots into BOOTSEL, and `picotool reboot` works
against the vendor reset interface.

## Configuring from the host

The board carries a second HID interface — a vendor usage page, one 64-byte
interrupt endpoint each way — that reads and writes the same config struct the
console edits. It needs no driver on any OS, and no administrator on Windows.

`scripts/detent_proto.py` is the host side of that protocol and its test
harness. It needs `pip install hidapi`, and on Linux it needs device permission:

```
# /etc/udev/rules.d/99-detent.rules
SUBSYSTEM=="hidraw", ATTRS{idVendor}=="2e8a", ATTRS{idProduct}=="000a", MODE="0660", TAG+="uaccess"
SUBSYSTEM=="usb",    ATTRS{idVendor}=="2e8a", ATTRS{idProduct}=="000a", MODE="0660", TAG+="uaccess"
```

Both lines, because the two hidapi backends open different things: hidraw opens
`/dev/hidrawN`, libusb opens the USB device node directly. `detent_proto.py
list` shows which you have — a `/dev/hidrawN` path against a `1-1:1.6` one. A
udev rule only fires when a device appears, so replug or `sudo udevadm trigger`
after writing it. Under WSL2, `TAG+="uaccess"` needs systemd-logind and may do
nothing; use `MODE="0666"` there.

```sh
./scripts/detent_proto.py list                  # what it sees, and why it picks one
./scripts/detent_proto.py hello                 # the handshake, decoded
./scripts/detent_proto.py dump                  # the config, in `d`'s exact format
./scripts/detent_proto.py bind 0 r0c0 key 0x1e  # rebind one cell and apply it
./scripts/detent_proto.py save 0                # persist it
./scripts/detent_proto.py selftest              # the whole wire contract
```

The same script runs on Windows (`py detent_proto.py ...`) and under WSL2 with
the board attached via usbipd-win. Its `bind` grammar and `dump` output are
deliberately identical to the console's, so a spec pasted from either works in
both — and the two dumps should be diffable line for line.

It does not carry its own copy of the firmware's constants. Sizes, offsets and
wire values are read from `protocol/constants.json`, which is generated from the
headers themselves and checked for drift by `check.sh`; see `protocol/README.md`
for why a hand-copied field offset was the one mistake nothing on the wire could
catch.

Everything staged over the wire is checked before it is allowed to matter: a
CRC over the whole payload, then a semantic pass that refuses an out-of-range
keycode, an unknown action type, or a non-zero reserved byte, naming the exact
offset it objected to. Nothing changes the running config until `apply`, and
like the console, `apply` and every flash verb refuse while a key is held.

## The configurator

`app/` is a static web app that talks to the board over **WebHID**, so it needs
no installer, no code signing and no notarization on any of Windows, macOS or
Linux. The cost is that it runs in Chromium browsers only — Chrome, Edge, Brave.
Firefox and Safari do not implement WebHID.

```sh
cd app
npm install
npm run dev          # http://localhost:5173
```

WebHID needs a secure context, which `localhost` is and `file://` is not, so a
built page must be served rather than opened off disk. On Linux, Chrome opens
`/dev/hidrawN` like anything else and wants the same udev rule as above.

**No board to hand?** Click *Try a simulated board*. `app/src/proto/mock.ts` is
the device's state machine reimplemented in TypeScript — the shared staging
buffer, all four transfer states, and every refusal in the order the firmware
produces it. The whole app is usable and testable against it, and the same mock
is what the test suite runs the client against.

Edits are local until you ask for them. **Write to board** applies to RAM;
**Save** persists to a flash slot. That split is the firmware's, not the app's:
every apply runs `config_changed()`, which drops latched bindings, stops the
macro player and releases sounding notes, so applying on every keystroke would
be user-visible. Because the console can edit the config behind the app's back,
every write is preceded by a single-frame CRC check of the live config, and a
change made elsewhere is reported rather than silently overwritten.

A backup is the raw 3288 bytes with nothing wrapped around them, which is why
`detent_proto.py write <file> --apply` reads one with no conversion. There is
also a *Show as console commands* export: every binding as a `bind` line in
exactly the syntax the console accepts, useful for diffing two configs.

Two limits, named rather than worked around: slots show metadata only, because
no verb reads a slot's payload without `LOAD`ing it over the live config; and
there is no live key highlighting, because the protocol has no device-to-host
direction yet.
