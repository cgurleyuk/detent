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

## Next (on hardware)

- Bring-up pass: all 16 keys report the right `rXcY`, no ghosting with 2-3 keys
  held in an L, both encoders track a fast flick, both switches report
- Confirm the linker really used 4 MB, not the 2 MB default
- Confirm XIP comes up at quad speed (W25Q32JVSSIQ factory QE bit is unverified)
- Tune `MATRIX_SETTLE_US` if any key sticks or ghosts (20 us is calculated, not measured)
- Verify the composite device: `lsusb -d 2e8a:000a -v` shows bcdUSB 2.10 and 4
  interfaces, a "detent" keyboard shows up in `libinput list-devices` (and never
  types), console/`r`/`b`/1200-baud/`picotool reboot` all still work, and on
  Windows the reset interface binds WinUSB driverlessly (the only real test of
  `PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF=3`)

## Later (staged plan in roadmap.md)

2. Hardcoded keymap — keys type, encoders do volume (step 2)
3. Config-as-data + macros: the serializable config struct (step 3)
4. MIDI mode: encoders → CC, keys → notes, runtime mode toggle (step 4)
5. Config persistence in spare flash, versioned + CRC (step 5)
6. Host config protocol over vendor HID reports (step 6)
7. Desktop configurator app, Windows first (step 7)

- Install picotool with libusb so `picotool load` / `reboot -f -u` work
