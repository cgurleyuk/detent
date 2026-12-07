# detent

Firmware and configurator for `detent`, a 4x4 macro keypad with two rotary
encoders on an RP2040.

It shows up as a USB keyboard, a MIDI controller, a serial console, and a
config interface. What every key and encoder does lives in one config:
keycodes, media keys, macros, MIDI notes and CCs, in two switchable layers.
Four profiles are stored in flash, and you can edit them from the console,
from a browser app, or from a Python script.

Out of the box, mode 0 (HID) has keys `r0c0`-`r3c2` typing `0`-`e`, encoder 0
on volume and encoder 1 skipping tracks. Mode 1 (MIDI) plays a chromatic run
from C3, with the encoders on CC 16 and CC 17. `r3c3` switches between the two
modes.

## Hardware (rev A)

| Signal | GPIO |
|---|---|
| COL0-COL3 | 0, 1, 2, 3 |
| ROW0-ROW3 | 4, 5, 6, 7 |
| ENC0 A / B | 8, 9 |
| ENC1 A / B | 11, 12 |

- RP2040 with a Winbond W25Q32JVSSIQ (4 MB) QSPI flash.
- 1N4148W matrix diodes, cathode toward the rows: the firmware drives the
  columns and reads the rows.
- EC11-footprint encoders without push switches.

Board definition: `firmware/boards/detent.h` (flash, platform) and
`firmware/src/board_pins.h` (pins, timing, capabilities).

## Repository

```
firmware/   RP2040 firmware (CMake, pico-sdk 2.3.0 fetched automatically)
protocol/   wire constants generated from the firmware headers
app/        browser configurator (Svelte + WebHID)
scripts/    check.sh, constants generator, detent_proto.py
```

## Build and flash

Needs `arm-none-eabi-gcc`, `cmake` >= 3.25, `ninja`, and network access on the
first configure (it downloads ~330 MB into `firmware/.deps/`).

```sh
./scripts/check.sh                                     # everything: firmware, constants, app tests
cd firmware && cmake --preset dev && cmake --build --preset dev
```

Output: `firmware/build/dev/detent_fw.uf2`. To flash, hold BOOTSEL while
plugging in (or send `b` on the console) and copy the UF2 to the `RPI-RP2`
drive.

## Console

Open the serial port with `tio /dev/ttyACM0` on Linux or PuTTY on Windows. The
firmware only prints while DTR is set, so `cat` stays silent. **Don't open the
port at 1200 baud**: that reboots the board into BOOTSEL.

| command | effect |
|---|---|
| `?` | help |
| `s` | state: mode, held keys, encoder positions |
| `d [n]` | dump the running config, or what slot `n` holds |
| `m` | cycle the mode |
| `r` / `b` | reset / reboot into BOOTSEL |
| `slots` | list the four profile slots |
| `save [n]`, `load <n>`, `use <n>` | save to a slot, load one, load one and boot from it |
| `name <n> <text>`, `erase <n>` | label or erase a slot |
| `defaults` | restore the compiled defaults (RAM only) |
| `set mode\|ch\|vel\|ccrel <v>` | settings |
| `bind <mode> <input> <spec>` | rebind one input |

Inputs are `rNcN`, `kN`, `eNcw`, `eNccw`, `eNsw`. A spec is `none`,
`key [mods] <keycode>`, `cons <usage>`, `macro <slot>`, `note <note> [vel]`,
`cc <cc> <val|step>`, `mode <n|cycle>` or `slot <n|next|prev>`. Numbers are
decimal or `0x` hex. `d` prints specs in the same form, so you can paste a
dumped line back into `bind`.

```
bind 0 r0c0 key 0x1e    # r0c0 types "1" in mode 0
bind 1 e0cw cc 16 2     # encoder 0 clockwise steps CC 16 by 2
save 0
```

Edits apply immediately and are lost on power-cycle until you `save`. The board
refuses writes while a key is held or a macro is playing.

## Configurator app

The latest release is live at **https://zeptoblog.com/detent/**. To run it
locally:

```sh
cd app && npm install && npm run dev    # http://localhost:5173
```

It runs in Chromium browsers only (Chrome, Edge, Brave), because Firefox and
Safari don't support WebHID. You can edit the running config or any stored
slot, save a backup file, and export the config as `bind` commands. *Write to
board* applies the edits, and *Save* stores them in a slot. With no board
connected, *Try a simulated board* runs the whole app against a mock device.
See `app/README.md`.

## Python client

```sh
pip install hidapi
./scripts/detent_proto.py hello | dump | bind 0 r0c0 key 0x1e | save 0 | selftest
```

`selftest` checks the protocol end to end. `--destructive` also tests flash,
on an empty slot (or the one named by `--slot`, which it backs up and restores). On Linux, both the script and Chrome need device access:

```
# /etc/udev/rules.d/99-detent.rules
SUBSYSTEM=="hidraw", ATTRS{idVendor}=="2e8a", ATTRS{idProduct}=="000a", MODE="0660", TAG+="uaccess"
SUBSYSTEM=="usb",    ATTRS{idVendor}=="2e8a", ATTRS{idProduct}=="000a", MODE="0660", TAG+="uaccess"
```

Replug after adding it. Under WSL2, attach the board with
[usbipd-win](https://github.com/dorssel/usbipd-win) and use `MODE="0666"`.

## Next

- A dedicated USB PID (pid.codes) instead of the generic Pico one
- Versioned builds of the hosted app, so older firmware keeps working
- Firmware updates from the app
- Live key highlighting in the app
