# plan

## The device

`detent` is a custom macro keypad / MIDI input device: 4x4 mechanical keys and two
rotary encoders on an RP2040 with 4 MB of QSPI flash. The end goal is a USB HID
macro pad plus a MIDI controller.

## This milestone (done)

Get the repo building and prove the hardware works: a barebones firmware that
reports every input over USB serial, and can be reset over USB.

Decisions, and why:

- **pico-sdk 2.3.0 fetched by CMake**, not a submodule and not `PICO_SDK_PATH`.
  Clone the repo and build. Costs ~330 MB into `.deps/` once, because the SDK's
  FetchContent pulls *every* submodule (tinyusb, lwip, mbedtls, btstack, cyw43),
  not just tinyusb. `.deps/` is shared between presets so it is paid once.
- **`pico_stdio_usb` (CDC) rather than hand-written TinyUSB descriptors.** ~50
  lines of USB code for now. Moving to a composite CDC+HID+MIDI device later is a
  contained change: a `tusb_config.h` and a descriptor set, with the input code
  untouched.
- **Polling, no interrupts and no timers.** `printf` from an IRQ would deadlock on
  the stdio mutex, and `stdio_usb_out_chars` blocks up to 500 ms when a connected
  host stops draining. Keeping everything on the main loop makes that a
  non-problem instead of a lurking one. The event ring absorbs the stall.
- **Encoders polled at 250 us, matrix at 1 ms.** A 20-detent EC11 flicked at
  ~10 rev/s yields a quadrature edge every ~1.25 ms, so a 1 ms poll would sit at
  roughly one sample per edge and drop counts. 250 us is 5x margin and costs
  nothing at 125 MHz.
- **Columns driven, rows sensed.** Forced by the diodes (cathode toward the rows):
  a row can only be pulled up through a diode from a high column.
- **Flat structure, no host test suite.** The user's call — this is small enough
  that hardware is the real test.

## Next milestones

1. Hardware bring-up (see `tasks.md`) — this firmware exists to make that possible.
2. USB HID: composite descriptors, keys to keycodes/macros.
3. USB MIDI: encoders to CC, keys to notes.
4. Configuration persisted in the spare flash (there is ~3.9 MB free).
