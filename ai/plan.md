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
  lines of USB code for this milestone. The bet was that moving to a composite
  device later would be a contained change — and it was: roadmap step 1 swapped
  the descriptors without touching the input code (see below).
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

## Composite USB device (roadmap step 1, done)

The SDK's default CDC-only descriptors are replaced with our own descriptor set
plus a TinyUSB config; `pico_stdio_usb` stays as the USB runtime. Decisions, and
why:

- **The compile-definition seam, not linking `tinyusb_device`.**
  `PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0` swaps in `src/usb_descriptors.c`,
  and `CFG_TUSB_CONFIG_FILE` injects `src/detent_tusb_config.h`, while
  `pico_stdio_usb` keeps owning `tusb_init()`, the background `tud_task()` IRQ,
  and every reset path (1200-baud touch, `picotool reboot`). Linking
  `tinyusb_device` directly would have silently disabled all of that.
- **Both HID report IDs (keyboard = 1, consumer control = 2) declared while the
  interface still sends nothing**, so step 2 is pure code with no descriptor
  change — any enumeration breakage is known to be this step's.

The sharp edges (what `CFG_TUSB_CONFIG_FILE` must not define, the
`PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF` default, Windows descriptor caching)
are recorded in `learnings.md`.

## Hardcoded keymap (roadmap step 2, done)

The deliberately boring layer over step 1: `src/hid.c` with a `const` keymap
(hex digits `0`..`f` for bring-up) and a `hid_task()` in the main loop. Zero
descriptor changes, as designed. Decisions, and why:

- **Keyboard reports are state-diffed, not event-driven.** `hid_task()` builds
  the 6KRO report from `matrix_state()` and diffs against the last accepted
  report. Self-healing (a failed send retries next iteration), no queue — and
  it must not consume the event ring, whose only consumer is the DTR-gated
  console: keys have to type with no terminal attached.
- **Encoders fold into one volume accumulator** via `encoder_position()`
  diffing, clamped to ±8 so a stalled host does not bank a tail of volume
  ticks. Both encoders do volume for now; step 3 differentiates them as data.
- **Sends are IRQ-masked and paced by polling `tud_hid_ready()`.** The SDK
  services `tud_task()` from an IRQ that can deadlock against our TinyUSB
  calls, and the completion callback runs in that IRQ context — details in
  `learnings.md`, "HID send side".

## Next milestones

The full staged plan to a configurable board with a desktop app is in
`roadmap.md`. In brief: bring-up → composite CDC+HID → hardcoded keymap →
config-as-data + macros → MIDI → flash persistence → config protocol →
desktop app.
