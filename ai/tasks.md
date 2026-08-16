# tasks

## Done

- CMake + pico-sdk 2.3.0 build, fetched by CMake (no `PICO_SDK_PATH`, no submodules)
- Custom board header: 4 MB W25Q32JV flash, W25Q boot2, no LED, default UART left
  undefined because GPIO0/1 are COL0/COL1
- Matrix scan (columns driven, rows sensed with pull-downs) with 5 ms per-key debounce
- Quadrature decode for both encoders, one event per detent, self-aligning phase
- Event ring decoupling scanning from USB output
- USB CDC console: event stream plus `?` / `s` / `r` / `b` commands
- Reset over USB three ways: `r`/`b` commands, 1200-baud touch, `picotool reboot`
- Composite USB device (roadmap step 1): own descriptors + TinyUSB config, CDC
  console unchanged plus an idle HID keyboard (keyboard + consumer report IDs
  already in the report descriptor for step 2)
- Hardcoded keymap (roadmap step 2): keys type hex digits `0`-`f` via 6KRO
  reports state-diffed against `matrix_state()`, both encoders send consumer
  volume, all sends IRQ-masked against the background `tud_task()` (see
  learnings.md "HID send side"). Encoder switches intentionally have no HID
  action — their physical existence is unverified
- Config as data + macros (roadmap step 3): `detent_config_t` in `src/config.h`
  with layout `static_assert`s, the default table in `src/config.c`, dispatch
  and the macro player in `src/actions.c`, and `src/hid.c` reduced to transport
  (composed report over a live layer + a macro layer, plus a consumer queue).
  Encoders are now differentiated as data (enc0 volume, enc1 track) and the
  shaft switches have actions. Console gained `d` (dump config)
- MIDI mode (roadmap step 4): USB-MIDI appended at interfaces 4/5 (reset keeps
  3), `src/midi.c` as a second transport alongside `hid.c`, config v2 with two
  binding layers plus a settings block, actions latched at press time, and
  `ACTION_MIDI_NOTE` / `ACTION_MIDI_CC` / `ACTION_MODE` implemented. Mode 1 plays
  chromatic notes from C3 with CC 16/17 on the encoders and sustain on enc0's
  switch; enc1's switch and console `m` flip modes
- Config persistence (roadmap step 5): four profile slots in the top 32 KB of
  flash, `src/storage.h` as the on-flash format and `src/storage.c` as the only
  file that touches flash, written through `flash_safe_execute()`. `config_init()`
  loads the boot slot and falls back to the compiled defaults; `config_changed()`
  + `actions_config_changed()` make a reload safe under a held key or a playing
  macro. The console is line-based now and gained `slots` / `save` / `load` /
  `use` / `name` / `erase` / `defaults` / `set` / `bind`
- Config protocol (roadmap step 6): a second HID interface at 6 with a vendor
  usage page and a 64-byte interrupt IN/OUT pair, `src/rawhid.c` as the frame
  transport and `src/proto.c` as the policy over it, with `src/proto.h` the third
  wire format after `config.h` and `storage.h`. Strictly host-driven
  request/response, fourteen verbs: handshake, chunked read and write around one
  staging buffer, apply, abort, defaults, and the six slot verbs. Nothing is
  applied before APPLY, which CRC-checks and then runs the new
  `config_validate()` — semantic validation that `config_init()` and
  `config_load()` also use, via the new `storage_slot_peek()`. The keyboard's
  endpoint size is pinned to a literal 16 so the shared `CFG_TUD_HID_EP_BUFSIZE`
  going to 64 cannot move it. `scripts/detent_proto.py` is the host side and the
  permanent test harness

## Next (on hardware)

- Bring-up pass: all 16 keys report the right `rXcY`, no ghosting with 2-3 keys
  held in an L, both encoders track a fast flick, both switches report
- Confirm the linker really used 4 MB, not the 2 MB default
- Confirm XIP comes up at quad speed (W25Q32JVSSIQ factory QE bit is unverified)
- Tune `MATRIX_SETTLE_US` if any key sticks or ghosts (20 us is calculated, not measured)
- Verify the composite device: `lsusb -d 2e8a:000a -v` shows bcdUSB 2.10 and 4
  interfaces, console/`r`/`b`/1200-baud/`picotool reboot` all still work, and on
  Windows the reset interface binds WinUSB driverlessly (the only real test of
  `PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF=3`)
- Verify the keymap: all 16 keys type the right hex digit **with no terminal
  attached** (proves HID does not depend on the DTR-gated console), and 7+ keys
  held gives first-six-win with no stuck keys on release
- Verify volume: both encoders move the OSD in both directions, and a hard
  flick stops moving promptly once the knob stops (the pending-tick clamp)
- Regression while typing: console event stream and `s`/`r`/`b` still work with
  the HID traffic flowing
- Press both encoder shafts and watch the console for `ENC SW` events — records
  whether the switches physically exist. They now also fire mute / play-pause,
  so the HID side is the same test

Step 3 (config as data + macros):

- `d` dumps the default table and matches `src/config.c`
- `r3c3` types `detent` + Enter once per press, no repeat while held, no stuck
  modifiers — and the repeated `t` proves steps are not being coalesced
- Hold a key *while* the macro plays: both appear, the macro is not starved,
  everything releases cleanly
- Mash `r3c3`: macros queue and play in order; overflow shows in `s` as a drop
  count rather than hanging
- Temporarily add a 500 ms `MACRO_DELAY` step and confirm the console event
  stream keeps flowing with correct timestamps during it — the delay must not
  block the scan loop
- enc0 changes volume, enc1 skips tracks (proves the encoders are data now)

Step 4 (MIDI mode):

- Enumeration first, before any note: `lsusb -d 2e8a:000a -v` shows 6 interfaces
  with the MIDI pair at 4/5, and `amidi -l` (or `aconnect -l`) lists detent.
  Console, `s`/`r`/`b`, 1200-baud touch and `picotool reboot` all still work
- On Windows: the device still shows a keyboard *and* a MIDI device, and the
  reset interface still binds WinUSB. This is the third interface layout under
  2e8a:000a, so expect to uninstall stale entries (Device Manager, show hidden
  devices) before it enumerates cleanly
- `m` on the console flips the mode and `s`/`d` report it; `d` dumps both layers
- Mode 1: `aseqdump -p <port>` shows Note On/Off per key with the right note
  numbers (48..63), and the notes sound in a DAW
- enc0 and enc1 move CC 16 and CC 17, both directions, and the value stops at 0
  and 127 rather than wrapping
- enc0's shaft switch sends CC 64 = 127 down, 0 up (sustain behavior)
- **The latch test:** hold a key in mode 1, flip the mode with enc1's switch
  while it is held, then release. No stuck note in the DAW, no stuck key on the
  host, and `s` shows nothing held
- Same test the other way: hold a key in mode 0, flip, release — no stuck key
- Flick an encoder hard in mode 1: CC messages keep up and stop promptly when
  the knob stops (the pending clamp still applies)
- Unplug the DAW / close the MIDI port, keep playing, reconnect: the board never
  hangs, `s` shows the drop counter moving, and no stale backlog plays out on
  reconnect
- Regression: mode 0 still types hex digits with no terminal attached, and the
  `r3c3` macro still plays

Step 5 (config persistence):

- Fresh device, never written: `slots` shows all four empty and boot slot 0, `d`
  says "from defaults" and matches `src/config.c`. This is the erased-flash
  fallback path, and it is also the first thing this firmware has ever done that
  would fail if the linker had really used 2 MB
- `set ch 5`, then power-cycle *without* saving: channel is 1 again. Nothing may
  persist by accident
- `set ch 5`, `save 0`, unplug and replug (not `r`): `d` shows channel 5. **This
  is the roadmap's "done when"**
- `bind 0 r0c0 key 0x1e`, `save 0`, power-cycle, press r0c0: the host types `1`
- Round-trip: `d`, then paste a cell's spec verbatim after `bind <mode> <input>`
  and confirm `d` is unchanged. What the dump prints, `bind` must accept
- `load 1` with slot 1 empty: refuses and leaves the active config alone
- `save 1`, `use 1`, power-cycle: `slots` shows slot 1 booting and active. Then
  `use 0` and confirm the switch works both ways
- Hold a key and type `save 0`: prints "busy", writes nothing
- Trigger the `r3c3` macro and `load 0` while it plays: the macro stops cleanly,
  `s` shows it idle, and no modifier is stuck on the host
- Mode 1, hold a key that sounds a note, then `load 0`: the DAW gets its Note Off
- `save 0` fifty times: `seq` climbs in `slots` and the console, HID and MIDI all
  still work — the repeated ~50 ms interrupts-off stalls must not wedge USB
- `erase 0`, power-cycle: back to compiled defaults, still enumerates

Step 6 (config protocol):

Verified on hardware 2026-08-16, over WSL2/usbipd, with `detent_proto.py`:
enumeration (7 interfaces, keyboard endpoint still 16 bytes, reset still at 3,
MIDI pair intact); handshake and board ID; a 41-chunk read whose CRC matches the
host's `binascii.crc32` byte for byte; `selftest` 24/24, every refusal landing on
the right status and the right offset; write + apply + read back byte-identical,
with exactly one byte moved; a macro slot rewritten over the wire; four frames
pipelined with no reply in between, all four answered, zero dropped. What is
left below needs a flash write, a held key, or a human watching what gets typed.

- Enumeration before any frame: `lsusb -d 2e8a:000a -v` shows **7** interfaces,
  a second HID at 6 carrying an interrupt IN *and* OUT endpoint, and the keyboard
  at 2 still reporting `wMaxPacketSize 16` — that last one is the test that
  `CFG_TUD_HID_EP_BUFSIZE` going to 64 did not leak into the keyboard's
  descriptor
- Console, `s` / `r` / `b`, the 1200-baud touch and `picotool reboot` all still
  work: the reset interface must still be number 3
- `ls /dev/hidraw*` shows one more node than before, and
  `scripts/detent_proto.py list` picks the right one and says why
- On Windows: keyboard, MIDI and the reset interface still bind as before, and
  the config interface appears as a plain HID device with no driver prompt. This
  is the fourth interface layout under 2e8a:000a — expect to uninstall stale
  entries first (Device Manager, show hidden devices)
- On Windows **without** administrator, `detent_proto.py hello` finds the config
  interface and *skips* the keyboard interface rather than failing on it
- `detent_proto.py hello` reports proto 1, config v2, 2264 bytes in 41 chunks,
  and a `board_id` matching the CDC serial string
- `detent_proto.py read` twice: byte-identical, both matching the CRC the device
  declared
- **The round trip:** `detent_proto.py bind 0 r0c0 key 0x1e`, then press r0c0 in
  a text field — it types `1`, not `0`, with nothing reflashed. **This is the
  roadmap's "done when"**
- Then `detent_proto.py save 0`, unplug and replug (not `r`): r0c0 still types
  `1`, and the console's `d` agrees with `detent_proto.py dump` line for line
- Edit a macro *step* over the wire, which the console cannot do: rewrite slot 0
  to type `wire` instead of `detent`, apply, press r3c3
- Round-trip the two front ends: paste a cell from `detent_proto.py dump` into
  the console's `bind` and confirm both dumps are unchanged
- **Refusals, each with its exact status:** hold a key and `save 0` →
  `ERR_BUSY`, nothing written; hold a key and `apply` → `ERR_BUSY`, the live
  config unchanged; corrupt one payload byte → `ERR_CRC` and the next `read` is
  unchanged; `key[0][0].type = 99` → `ERR_INVALID` at offset 8; `reserved[0] = 1`
  → `ERR_INVALID` at offset 188; `save 9` → `ERR_ARG`; `load` an empty slot →
  `ERR_SLOT_EMPTY`
- Interleave a read into a half-finished write: the write is abandoned, the next
  `WRITE_CHUNK` gets `ERR_SEQUENCE`, and a `hello` recovers
- Kill the harness mid-write (Ctrl-C between chunks), then `hello` and a full
  write: it succeeds, and the config was never half-applied. Same after an
  unplug/replug mid-write, with `hello` showing the transfer idle
- **The sustain test:** in mode 1, hold enc0's shaft switch (CC 64 = 127) and
  `apply` — it must refuse with `ERR_BUSY`. Then, holding it, use the console's
  `m` and `load`: the DAW's sustain pedal must come back up, on the channel the
  press used
- **The latch test, over the wire:** hold a key in mode 1, `apply` a config that
  rebinds that key, release. No stuck note, no stuck key, `s` shows nothing held
- **Stress:** `detent_proto.py read` 200 times in a loop while typing on the
  board and turning both encoders. Every read verifies its CRC, no keystroke is
  dropped, the console event stream keeps flowing, and `s` shows `0 dropped`
- **Stress:** `save 0` over the wire fifty times: `seq` climbs in `slots`, and
  HID, MIDI and the console all survive the repeated interrupts-off stalls
- **Stress:** fire two frames back to back without waiting for the first reply.
  The device answers both, or reports the loss in `rx_dropped` — never wedges,
  and never answers the wrong `seq`
- Regression: with the harness idle but the device open, mode 0 still types hex
  digits with no terminal attached, the `r3c3` macro still plays, both encoders
  still move volume and track, mode 1 still sounds notes in a DAW, and every
  step-5 console command behaves as it did

## Later (staged plan in roadmap.md)

7. Desktop configurator app, Windows first (step 7)

- Install picotool with libusb so `picotool load` / `reboot -f -u` work
