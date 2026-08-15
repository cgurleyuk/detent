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

## Config as data + macros (roadmap step 3, done)

The load-bearing step: device behavior stops living in code and becomes a pure
function of `detent_config_t` (`src/config.h`). Steps 5, 6 and 7 are each a thin
layer over that same struct, so its layout is decided here and inherited
everywhere. Decisions, and why:

- **The struct is designed as a wire format first, a runtime model second.**
  `src/config.h` includes nothing from the SDK or TinyUSB, so a host tool can
  compile it verbatim. POD, naturally aligned (no `packed` — on Cortex-M0+ a
  packed member compiles to byte-wise access and its address is not safely
  takeable), no bitfields, no enum-typed members. `static_assert`s on `sizeof`
  and four `offsetof`s are the actual test for the file: a silent layout change
  fails the build instead of corrupting a flash image later.
- **Fixed macro slots (16 x 32 steps), not a packed pool with (offset, length).**
  Wastes a little flash on short macros and buys three things worth more: a host
  editor rewrites a slot in place with no compaction, the protocol payload is
  fixed-length, and the whole config is 2176 bytes — one 4 KB flash sector with
  room for step 5's header and CRC.
- **The active config is a RAM copy from the first commit**, even though nothing
  writes to it yet. 2.2 KB of 264 KB, and it is the entire seam for what comes
  next: step 5 makes `config_init()` try flash and fall back to the defaults,
  step 6 has the host write into that buffer. Neither touches a line outside
  `config.c`.
- **MIDI and mode-switch action values are reserved but unimplemented.** Step 4
  fills them in without renumbering anything a host may already have stored.
- **`hid.c` lost all policy and became transport.** It owns the composed report
  and the consumer queue and is still the only file that calls TinyUSB (the
  `save_and_disable_interrupts()` rule is unchanged). `actions.c` owns the
  config-to-intent mapping and the macro player.
- **Two report layers, macro keys placed first.** A macro plays while physical
  keys may be held, and both must appear in one 6KRO report; filling macro
  keycodes before live ones stops six held keys from starving a macro
  mid-flight. Duplicate usages are de-duplicated — a macro tapping `3` while `3`
  is held would otherwise emit a malformed report.
- **The macro player advances only when `hid_idle()`.** Without that gate, two
  steps inside one endpoint interval collapse into a single diff and the host
  never sees the first — see `learnings.md`, "Macros and the report diff". The
  same gate is what paces the player to the 1 ms `bInterval` with no timer.
- **`MACRO_DELAY` is a deadline, not a sleep**, and a finished macro releases
  everything it still holds, so a config missing a `MACRO_RELEASE` cannot leave
  a modifier stuck down.
- **Encoder rotation bound to a keycode routes through the player** as a
  one-step inline macro. A detent has no release edge, so the key must be
  tapped, and a tap is a two-report sequence that only the player can pace.

Costs, measured against step 2: +4608 bytes of flash (2176 of it the `const`
default config) and +2328 bytes of RAM (2176 of it the active copy).

## MIDI mode (roadmap step 4, done)

The board becomes a MIDI controller as well as a macro pad: a third USB function
plus a second binding layer. Decisions, and why:

- **MIDI is appended at interfaces 4/5, not inserted.** The reset interface
  keeps number 3, so `PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF` and its
  static_assert do not move and Windows keeps binding WinUSB to the right place.
  It also has to stay last: `TUD_MIDI_DESCRIPTOR` emits no IAD, so its two
  interfaces are grouped only by the AudioControl header's `baInterfaceNr`,
  which the macro hardcodes to `itfnum + 1`.
- **Modes are binding layers, capped at two.** Every input is looked up as
  `[mode][index]`, so the same key is a hex digit in mode 0 and a note in mode 1.
  This is the layer feature the roadmap said to resist, admitted deliberately and
  bounded: `MODE_COUNT` is 2, there is no per-key layer-hold, and raising it is a
  one-line change if the board ever wants a third.
- **Config version 2, and this was the last free moment for it.** The mode
  dimension moves every offset after `key[]`, and the settings block (default
  mode, MIDI channel, velocity, CC flavor) comes out of `reserved`. Before step 5
  that costs nothing, because no image has ever been persisted and no host has
  stored a byte. The same change after step 5 is a flash migration.
- **Actions are latched at press time.** `actions.c` copies the resolved action
  when an input goes down and replays the copy on the way up. Without it a mode
  flip mid-hold releases something the press never sent -- a stuck keycode, or a
  note that hangs in the DAW. Step 6 needs exactly the same property when the
  host rewrites the config under a held key.
- **A mode switch releases everything the outgoing layer had going**, including
  notes, unconditionally rather than only for inputs believed to be down. A key
  still physically held produces no new edge and finds a cleared latch on
  release, which is the intent: it must not release under the new layer.
- **`tud_midi_packet_write`, not `tud_midi_stream_write`.** The packet form is
  all-or-nothing; the stream form can consume part of a message and leave the
  rest in driver-internal state, which is not something to retry against.
- **The MIDI queue reserves headroom for Note Off**, and is sized so that every
  input on the board (16 keys + 2 switches) can be released in one call. A
  dropped Note On is a missing note; a dropped Note Off is a note that hangs
  until someone finds the panic button.
- **Encoder CC is absolute by default**, with a `midi_cc_relative` setting for
  binary-offset relative. Absolute needs no host-side setup anywhere; relative is
  what an endless knob wants in a DAW that can be told which flavor to expect.
  The absolute value is firmware state, not config: the DAW owns the real one.
- **Host-to-device MIDI is drained and discarded.** Nothing consumes it, but
  `tud_midi_packet_read()` is what re-arms the OUT endpoint, and an unread bulk
  OUT NAKs forever once its FIFO fills -- a DAW sending clock gets there in
  seconds. It is also the seam for host-driven features later.

Costs, measured against step 3: +3240 bytes of flash and +884 bytes of RAM (the
MIDI class driver and its FIFOs, the second layer of bindings, the 128-byte CC
value table and the per-note channel array).

## Next milestones

The full staged plan to a configurable board with a desktop app is in
`roadmap.md`. Remaining: flash persistence → config protocol → desktop app. Each
is a layer over the step-3 struct rather than a change to it.
