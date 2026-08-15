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

## Later (staged plan in roadmap.md)

4. MIDI mode: encoders → CC, keys → notes, runtime mode toggle (step 4)
5. Config persistence in spare flash, versioned + CRC (step 5)
6. Host config protocol over vendor HID reports (step 6)
7. Desktop configurator app, Windows first (step 7)

- Install picotool with libusb so `picotool load` / `reboot -f -u` work
