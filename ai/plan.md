# plan

Firmware paths here are relative to `firmware/` — this document was written
before the tree moved there to make room for the desktop app, and the paths were
left as they read at the time rather than rewritten through a record of past
decisions.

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

## Config persistence (roadmap step 5, done)

The config stops being compiled in. Decisions, and why:

- **Four profile slots, not one blob.** The roadmap said one; a board that is a
  macro pad in mode 0 and a MIDI controller in mode 1 wants more than one saved
  arrangement, and slots are the same machinery with an index on it. Slot 0 with
  nothing else used *is* the single-config case, so nothing was paid for the
  generality. A separate directory sector records which slot boots: putting that
  byte inside a slot would be circular, and switching profiles would mean
  rewriting 2264 bytes to change one.
- **The region is the top 32 KB, and the image is checked against it at boot.**
  Flash grows up from `0x10000000`, config grows down from the end, so neither
  moves when the other does. Nothing at link time enforces the gap -- there is no
  custom linker script here and adding one to carve out 32 KB is a bigger lever
  than the problem -- so `storage_init()` compares `__flash_binary_end` against
  the region base once and latches a flag that makes every write refuse and say
  why. Today the image ends at 0x1000cb44 and the region starts at 0x103f8000.
- **One sector per slot, so a write is one erase plus one program.** That is
  precisely what `config.h`'s "under 4096 bytes" assert was for. The sector is
  staged in a 4 KB RAM buffer and programmed whole: there is no window in which a
  page carrying a valid magic has been written but the payload behind it has not,
  and no slot can damage its neighbour.
- **`flash_safe_execute()` rather than a bare `save_and_disable_interrupts()`.**
  Both reduce to the same thing on a single-core build, but this way the SDK owns
  the correctness argument. It needs `PICO_FLASH_ASSUME_CORE1_SAFE=1` to work at
  all without `pico_multicore` -- omit it and every write returns
  `PICO_ERROR_NOT_PERMITTED`, or asserts, since `PICO_FLASH_ASSERT_ON_UNSAFE`
  defaults to 1.
- **Validation is layered and cheapest-first**: header magic, then version, then
  payload size, then a CRC-32 of the payload, then the payload's own
  magic/version/size. An erased sector is all `0xFF` and dies on the first test,
  so the fresh-device path and the corrupt-flash path are deliberately the same
  path: fall back to the compiled defaults. A bad *directory* means "boot slot 0"
  rather than a refusal to boot -- losing which profile was selected is
  recoverable, not booting is not.
- **`storage.c` is bytes, `config.c` is policy.** The storage layer knows nothing
  about what a config means and never prints, the way `hid.c` and `midi.c` are
  transport only. Nothing above `config.c` learns that flash exists --
  `config_init()` still has the signature it had in step 3, and `main.c` did not
  change.
- **`storage.h` is a second wire format**, so it follows `config.h`'s rules for
  the same reason: the desktop app will parse a slot image, so a host compiler
  must be able to build the header. That is why `FLASH_SECTOR_SIZE` is spelled
  out as `STORAGE_SECTOR_SIZE` and cross-checked against the SDK in the `.c`.
- **`config_changed()` is the single seam for "the config moved under you."**
  The press-time latch from step 4 already protects a held key, but the macro
  player does not have that property: `macro_program()` hands back a pointer
  *into* the live config and walks it across many main-loop iterations. So a
  reload stops the player rather than trusting it, drops every latched binding,
  and sounds every Note Off. (It re-seeded the mode from `default_mode` too,
  until ACTION_SLOT below made that the wrong answer.) Step 6 gets this for
  free -- writing the active config is the same event as loading a slot.
- **Writes refuse while input is live.** A held key, a down encoder switch or a
  playing macro means "busy", because the erase stalls the world for tens of
  milliseconds with interrupts off and would strand a report mid-flight. The
  console prints and flushes *before* entering the stall, never during: nothing
  drains the CDC port while interrupts are masked.
- **The console went line-based.** The new commands take arguments, which one
  char per loop iteration cannot express. The one-letter commands survive
  verbatim and now need Enter, and the console echoes what is typed because tio
  and picocom both leave local echo off.
- **`set` and `bind` exist because otherwise there was nothing to save.**
  Nothing mutated the active config at runtime, so `save` could only ever have
  persisted the compiled defaults, and "a config change survives power-cycle"
  would have been untestable. `bind`'s vocabulary deliberately mirrors
  `print_action()`, so a line of `d` output can be typed back in. Editing macro
  *steps* is left to the desktop app; they persist as part of the blob either way.
- **Numbers are decimal or explicit `0x`, never octal.** The first cut used
  `strtoul(base 0)`, which rejects the bare hex `d` was printing (`kc=1e`) and
  silently reads `010` as 8 — so the obvious move, pasting a cell out of the
  dump, failed every time. Bare hex stays rejected because `10` cannot mean both
  10 and 16; instead `print_action()` emits the `0x` and drops its `mod=`/`vel=`
  labels, which is what actually makes the dump re-typable. The parser is
  hand-rolled, so `<stdlib.h>` is gone from `console.c`.
- **No wear levelling and no A/B journalling.** One erase per explicit `save` at
  100k cycles a sector is decades of human-scale use. A power loss mid-write
  corrupts that one slot, which then fails its CRC and falls back -- reported,
  not silent.
- **`CONFIG_VERSION` stayed at 2.** The struct did not move, which was the point
  of doing the v2 reshuffle before this step. From here a layout change costs a
  migration.

Costs, measured against step 4: +8068 bytes of flash (`storage.c`, the command
parser, and newlib's `strtoul`) and +4488 bytes of RAM, 4096 of it the sector
staging buffer.

## Config protocol (roadmap step 6, done)

The config is now readable and writable by a program, over a second HID
interface, without reflashing. `src/rawhid.c` moves 64-byte frames and
`src/proto.c` decides what they mean; `src/proto.h` is the third wire format,
after `config.h` and `storage.h`. `scripts/detent_proto.py` is the host side and
the permanent test harness.

Decisions, and why:

- **A second HID interface, not vendor reports on the keyboard's.** The roadmap
  called for the latter; it does not survive contact with the hosts it was meant
  to please. Windows and macOS both refuse user-mode access to keyboard
  top-level collections, so a configurator would have had to find the vendor
  collection through per-collection device paths — exactly the fragility the
  choice was supposed to avoid. Interface 2 also has no OUT endpoint, so every
  host-to-device frame would have gone through control-pipe SET_REPORT, and
  report IDs would have cost a byte of every frame. A vendor usage page on its
  own interface is what QMK/VIA raw HID does, which is why hidapi and WebHID
  need no persuading.
- **Appended at interface 6, never inserted.** Same rule that put MIDI at 4/5:
  the reset interface number is pinned by a CMake define, and
  `TUD_MIDI_DESCRIPTOR` hardcodes its AudioControl `baInterfaceNr` to
  `itfnum + 1`, so the MIDI pair must stay adjacent. Appending is the only move
  that disturbs neither. Verified out of the built image rather than assumed.
- **The keyboard's endpoint size is now a literal 16, not
  `CFG_TUD_HID_EP_BUFSIZE`.** That macro is global to every HID instance and had
  to become 64 for the config interface. Left as it was, it would have raised the
  keyboard's `wMaxPacketSize` from 16 to 64 — a host-visible change to a
  descriptor Windows has already cached, buying nothing. The two constants now
  deliberately disagree, which is why there is both a comment and a
  `static_assert` on it: this reads as a bug otherwise, and "fixing" it would be
  a regression.
- **Strictly host-driven request/response, one frame each way.** No unsolicited
  device frames, so the IN endpoint is silent unless something was asked and
  there is no race between a response and an event. Commands `0x80`–`0xFF` are
  reserved for the device-originated direction step 7 will want, so that door
  stays open without being designed now.
- **The frame header is 8 bytes, not 4.** `seq` is echoed, because a host that
  times out once is otherwise permanently one frame out of phase and every such
  bug presents as data corruption. `len` states the short final chunk instead of
  making the host infer it. Costs three chunks out of 41.
- **Received frames go into a ring, not a slot.** TinyUSB re-arms the OUT
  endpoint into the same buffer the instant `tud_hid_set_report_cb` returns, so
  a "latest frame" slot loses requests silently. Four deep, single-producer /
  single-consumer: the producer is `tud_task()` and the consumer is
  `proto_task()`, which never prints and therefore can never be nested inside
  the producer — which is what lets the receive path skip interrupt masking.
- **Nothing is applied before APPLY.** So every way a transfer can end badly —
  a stray verb, an abort, a host that dies mid-write, a replug — costs exactly
  nothing, and there is no half-written config to reason about. A BEGIN verb
  seizes the staging buffer; a continuation verb at the wrong moment is refused
  without disturbing what is in flight. Deliberately no timeout: a stale
  transfer costs nothing, and a timer would only create a way for firmware and
  host to disagree about whose fault a failure was.
- **`config_validate()` rejects rather than sanitizes.** A clamp breaks
  byte-identical write-then-read, which is the property the desktop app gets
  built on; the one entity that can fix a bad config is on the other end of a
  synchronous request; and a fault code plus an offset points at the offending
  cell where a clamped value points at nothing. It is deliberately stricter than
  `actions.c`, which tolerates an unknown action type on purpose so a slot
  written by a newer build degrades to "that key does nothing".
- **Validation is not only for the protocol.** `storage.c` checks the container
  and stops, which left "intact but nonsense" as a way to boot. `config_init()`
  and `config_load()` now validate before copying — through the new
  `storage_slot_peek()`, which reads the payload where it lies in XIP rather
  than needing a second 2.2 KB buffer, so a rejected slot still leaves the live
  config untouched.
- **APPLY, LOAD and DEFAULTS refuse while anything is held**, not just the four
  flash verbs. This qualifies step 5's claim that `config_changed()` makes a
  reload safe under a held key: it is true for keys, macros and notes, and it
  was not true for a held CC, whose owed 0 nobody sent. That is fixed
  separately, but gating every state-changing verb on one condition removes the
  class rather than the instance.
- **The two front ends share one vocabulary.** `detent_proto.py`'s `dump` emits
  exactly what the console's `d` emits and its `bind` parses exactly what the
  console's `bind` parses, down to refusing bare hex. So the two implementations
  can be diffed against each other on hardware, which is a free check on the
  whole struct layout — and a spec pasted from either works in both.

Costs, measured against step 5: +3528 bytes of flash and +2988 bytes of RAM
(2264 of it the staging buffer, 336 the HID driver's second set of endpoint
buffers, the rest the receive ring and the held response frame).

## Step 7 — the desktop configurator

A static web app over **WebHID**, in `app/`. One artifact covers Windows, macOS
and Linux with no installer, no code signing and no notarization; the cost is
that it runs in Chromium browsers only. The firmware had already assumed this —
the config interface exists as a separate vendor-usage HID interface precisely so
a configurator can open it without being a driver, and `usb_descriptors.c` names
WebHID as an intended client.

Decisions, and what each one is buying:

- **`protocol/` before the app.** `detent_proto.py` hand-copied the firmware's
  constants, and a TypeScript client would have made a third copy. The mirror
  was only *partly* self-checking, and the gap is specific: HELLO reports the
  protocol version, config version, config size and frame size, and `hello()`
  compares all four — but nothing on the wire reports a **field offset**. A
  rearrangement inside `detent_config_t` that preserved `sizeof` would have
  sailed through the handshake and then read and written the wrong bytes,
  silently, which is the worst failure this protocol has available. So
  `gen_constants.c` includes the real headers and prints everything through
  `sizeof` and `offsetof`, `check.sh` fails on any drift, and `detent_proto.py`
  was ported onto it *first* — proving the mechanism before a new client
  depended on it, and deleting the block that was the hazard.
- **`src/usb_ids.h`.** VID/PID, the interface numbers and the config interface's
  usage page were locked inside `usb_descriptors.c`, behind TinyUSB includes no
  host tool can compile. The definitions moved to a fourth host-parsable header;
  the `static_assert`s that tie them to TinyUSB and the SDK stayed where those
  headers exist. One was added: the usage page is now pinned against TinyUSB's
  own `HID_USAGE_PAGE_VENDOR`, because a host filtering on 0xFF00 and a device
  advertising something else presents as "no device found" with nothing to grep.
- **`Transport` is an interface, and `mock.ts` implements it.** The mock is the
  device's state machine in TypeScript — the shared staging buffer, all four
  `proto_state` values, every refusal in the order `proto.c` produces it. That
  makes the whole app developable and testable with no hardware, and it makes a
  native build later a matter of one new implementation rather than a rewrite.
  It also has a limit worth naming: the mock and the client share `crc32.ts` and
  `validate.ts`, so nothing in the contract test can catch either diverging from
  the firmware. Those are covered by published CRC vectors and by fault offsets
  transcribed from `config.c` by hand.
- **A local working copy, written on demand.** Not applying on every keystroke,
  for two reasons that compound: there is no partial-write verb, so one cell
  costs a full read, write and apply; and every APPLY runs `config_changed()`,
  which by design drops every latched binding, stops the macro player and
  releases sounding notes. Thirty of those while someone drags a slider would be
  audible. Explicit apply also matches the firmware's own atomic commit.
- **Drift detection is one frame.** The console can edit the config behind the
  app's back. `READ_BEGIN` already returned a CRC-32 of the live config without
  sending any of it, so the check was free: compare before every write, and
  offer to re-read rather than silently discarding someone's `bind`.
- **The config stays bytes.** Held as the 2264 bytes the device sent and patched
  in place, never parsed into an object and rebuilt — the same reason
  `detent_proto.py` gives. A round trip has to be byte-identical, and the surest
  way to keep it that way is to never rebuild the struct. The backup format is
  those bytes and nothing else, which is why `detent_proto.py write` reads an
  app backup with no new code.
- **Svelte 5**, chosen for a first frontend: assignment triggering an update is
  the model closest to ordinary Python intuition, and the shipped bundle carries
  no framework runtime. Its one real cost is documentary — runes are new enough
  that most Svelte material online is Svelte 4 and does not work — so the
  version is pinned exactly and `app/README.md` carries a runes cheat-sheet
  covering every pattern the app uses.

What the firmware still cannot do, and the app therefore does not pretend to:
there is no device-to-host path (commands 0x80–0xFF are reserved and nothing
emits them), so live key highlighting is firmware work; and no verb reads a
slot's payload without `LOAD`ing it over the live config, so slots show metadata
only. Both are named as limits in the UI rather than worked around.

## Random waits in macros (config v3)

A `wait` step took one absolute number of milliseconds; it now takes a range and
draws uniformly from it every time the step plays, so a macro's timing can look
human instead of machine-stamped. Decisions, and why:

- **The step cell grew rather than the range being squeezed into `arg8`.**
  `macro_step_t` had exactly one spare byte, which could have carried a jitter of
  0-255 ms on top of the base wait. That fits in the existing format and buys
  nothing anyone asked for: "wait one to four seconds" does not fit in it, and
  encoding the top as a fraction of the bottom buys the range back at the cost
  of a bound that quantises under the user. `macro_step_t` is 6 bytes now and
  both ends are exact. If the format has to break, it should break once and land
  the honest encoding.
- **`CONFIG_VERSION` 2 -> 3, and this is the first bump that costs anything.**
  Step 5 recorded that v2 was the last free one. The bill: every saved slot is
  invalidated and every `.detent` backup stops loading. What made it survivable
  is that both clients already checked `config_version` in the HELLO handshake,
  so a skew is a sentence rather than a corrupt write, and a slot that fails its
  version check was already treated exactly like an empty one -- the board boots
  the compiled defaults and says so.
- **`offsetof(macro) == 216` did not move**, because the pool is last in the
  struct and `macro_step_t` aligns to 2. Only `sizeof` changed, 2264 -> 3288, and
  `PROTO_CHUNKS` with it, 41 -> 59. Everything downstream of that is computed:
  the staging buffer, the sector buffer, the chunk count, `constants.json`.
  Nothing needed hand-editing to follow the struct, which is the whole argument
  for generating the wire constants.
- **The range extends the existing `MACRO_DELAY`; there is no second opcode.**
  A new op would have been the safer choice against firmware that predates it --
  it would be rejected rather than silently ignored. The version bump makes that
  moot: `config_validate()` checks the header before it reaches a step, so old
  firmware refuses the whole config with a clearer fault than either alternative
  would have produced. That left the simpler data model, where every macro
  written before this field existed still means exactly what it meant.
- **`arg16b == 0` is an exact wait, and a range must be strictly wider than
  that.** Equal bounds would be a second spelling of "wait exactly N", and every
  other op must leave the field zero. Both rules exist for the same reason the
  dead space past `MACRO_END` is validated: an accepted config is canonical, so
  a host that reads, edits one step and writes back cannot smuggle anything into
  bytes it did not mean to touch, and the next field to want those bytes does not
  inherit garbage.
- **`pico_rand` rather than a hand-rolled PRNG.** The firmware had no randomness
  at all. `get_rand_32()` is in the SDK already fetched under `.deps/`, seeds
  itself from the ROSC and the board ID, and costs one line of CMake. It seeds
  lazily on first call, so `actions_init()` calls it once and throws the result
  away -- the tens of microseconds belong at boot, not inside a player trying to
  hit a 1 ms report interval. The modulo bias over a span of at most 10001 values
  is under one part in 400k, so there is no rejection sampling.
- **The draw happens per play, not per macro.** It sits in the `MACRO_DELAY` arm
  of `macro_tick()`, which is entered once per step, so firing the same key twice
  does not wait the same twice. Nothing else in the player changed: `resume_at`
  was already the only delay state, and the deadline gate still sits above the
  `hid_idle()` gate, so a two-second random wait still lets the matrix scan and
  the console drain.
- **`Cell` and `Step` are separate types in the app now.** They were one 4-byte
  shape shared by `action_t` and `macro_step_t`, and one `CELL_SIZE` addressed
  both. A shared stride that is wrong for one of two regions drifts a little
  further out with every slot, so the split is the point; `locate()` in
  particular has to use the right one or an `ERR_INVALID` offset highlights the
  wrong cell. `arg16b` is optional in TypeScript and absent means zero, which is
  what `MS_TAP` and friends do on the firmware side.

Costs, measured against the previous commit: +2768 bytes of flash (1024 of it
the larger `const` default config, the rest `pico_rand`) and +2100 bytes of RAM
(1024 the active config, 1024 the protocol staging buffer). The config is 3288
of the 4080 bytes a slot's sector can hold.

## Profile switching from a key (ACTION_SLOT)

The board has had four profile slots since step 5, but the only way to change
which one is running was a terminal or the app. `ACTION_SLOT = 7` binds
`config_load()` to an input: either a named slot, or `next`/`prev` so that one
key walks the ring.

Decisions, and why:

- **It costs no format bump.** Appending an enumerator leaves `action_t` at four
  bytes and every offset where it was, which is exactly what `config.h`'s "never
  renumber, only append" was written to buy. `CONFIG_VERSION` stays 3, so every
  saved slot and every `.detent` backup survives -- the opposite of what the v3
  bump above cost. The whole change is 704 bytes of flash and no RAM.
- **This is not the config-model creep the roadmap warns about.** No new
  concept, no new struct field, no layering. The device could already load a
  profile; the only new thing is that an input can ask it to.
- **A load, never a `use`.** Pointing the boot slot at something erases the
  directory sector, ~50 ms with interrupts off, and this action fires with a key
  physically held by definition -- that would strand a HID report mid-flight.
  So the switch is RAM-only and a power cycle comes back where the directory
  says. A sticky variant would have to be a console or host verb, where the
  board can be known idle first.
- **Two sentinels rather than a signed argument.** `SLOT_NEXT` and `SLOT_PREV`
  sit above any real slot the way `MODE_CYCLE` sits above any real mode, so the
  validator reads as one more `||` and the grammar stays two words rather than a
  sign character. `SLOT_NEXT` collides numerically with `CONFIG_SLOT_NONE`; they
  are an `arg8` and an `active_slot` field value and never meet.
- **No `CONFIG_SLOTS`.** The bound is `STORAGE_SLOTS`, which `config.c` already
  includes and already spells that way in `config_save()` and `config_load()`.
  `config.h` cannot see it -- the include runs the other way -- but nothing in
  `config.h` needs it, so a second name for 4 would have been pure drift risk.
- **`next` and `prev` skip what will not load.** Empty and corrupt are one state
  everywhere else in this tree, and a board with slots 0 and 2 written must not
  dead-end on 1. Cheap, too: `slot_payload()` rejects an erased sector on three
  header comparisons before it would CRC 4 KB of nothing.
- **Stepping onto the slot already active is a no-op.** The bytes would be
  identical but the reload is not free -- it still drops every held key and
  every sounding note. That is the same early return `actions_set_mode()` makes
  for `next == mode`. From the compiled defaults there is no current slot, so
  the search starts at 0 going up and at the top going down.
- **The mode is now preserved across a reload, not re-seeded.** This is the one
  decision that reaches past the feature. `default_mode` was applied on every
  `config_changed()`, which would mean a profile switch could drop the player
  out of the MIDI layer mid-set; and once that is wrong for ACTION_SLOT there is
  no argument for `load`, `defaults` or a host APPLY behaving differently.
  `default_mode` is now what it says on the tin -- the mode the board *boots*
  into. The value is still clamped on reload, in case a config from another
  build names a layer this one does not have.
- **The reload happens underneath its own caller, and that is left visible.**
  `config_load()` memcpy's a whole config over the buffer `config_active()`
  hands out, from inside `actions.c`'s dispatch switch. Nothing reads a stale
  view -- `input_edge()` copies into `held[]` first and `arg8` is evaluated as
  an argument -- but any other edge in the same 1 ms scan is then dispatched
  under the incoming profile. That is the honest answer rather than a bug: the
  new profile is in force from that instant, which is exactly what ACTION_MODE
  already does to `mode`.
- **The console polls rather than being told.** A switch that came from a key
  would otherwise be silent, so `console_task()` compares `config_slot()` once
  per iteration and prints on change. Not an `events_push()`: the ring belongs
  to the scanners, and `actions.h` says so. `handle_line()` re-syncs the
  comparison afterwards so `load` and `use` do not announce themselves twice.
- **The app polls too, because the protocol will not push.** "No unsolicited
  device frames ever" is a load-bearing invariant, so the only way to notice a
  device-side switch is to ask. `refreshStatus()` had been written and never
  called; it now runs once a second and treats a moved `active_slot` as drift,
  naming the slot so the banner can say what happened instead of guessing at a
  console edit. That poll is also the first caller in the app that fires on its
  own schedule, so requests are serialized now -- `DetentClient` refuses a
  second request while one is in flight, and a poll landing a millisecond before
  a click would otherwise have failed the click.

Costs, measured against the previous commit: +704 bytes of flash, no RAM. The
config is still 3288 bytes and still version 3.

## Editing a slot without loading it (SLOT_READ_BEGIN, SLOT_WRITE)

The app could only ever edit what the board was *running*. Reading was
`config_active()` unconditionally and the only route into a slot was APPLY then
SAVE, so "open slot 2 and change a binding" meant making the board play slot 2
to look at it. `SlotManager.svelte` said so in its own header, and `tasks.md`
had the missing verb as a Later item. Two appended verbs close it:
`SLOT_READ_BEGIN` stages a stored slot, `SLOT_WRITE` commits the staging buffer
into one.

Decisions, and why:

- **A pair, not just the read.** The read alone would have made slots
  inspectable and still not editable — writing an edited slot would have gone
  back through APPLY, which is exactly the disturbance the feature exists to
  avoid. The verbs are only useful as a matched set.
- **It costs no `PROTO_VERSION` bump.** Appending a command is what `proto.h`
  said from the start a host learns about from HELLO and refuses if it does not
  know. Same property `ACTION_SLOT` used on the config side, for the same
  reason, and this time it was already written down.
- **`SLOT_WRITE` is a sibling of `APPLY`, not a layer over it.** Same
  staged-ness check, same CRC, same `config_validate()` returning the same
  `config_fault_t` at the same offset. Only the last line differs. A config that
  APPLY would refuse must not be able to reach flash by another door, and the
  cheapest guarantee of that is for the two to be the same code in the same
  order.
- **`storage_write_slot()`, never `config_save()`.** `config_save()` sets
  `active_slot` to the slot it wrote. The board carrying on untouched is the
  entire point, so claiming the write moved it would be a lie the app then
  draws.
- **Neither verb calls `config_changed()`.** Not an oversight worth checking
  twice: the actions layer holds pointers into the *live* config, and not one
  byte of it moved. `gate_flash()` is still there, but only for the reason it
  exists — 50 ms with interrupts off would strand a report — not because a
  binding might be latched.
- **`SLOT_READ_BEGIN` refuses before it seizes the staging buffer**, unlike
  every other BEGIN. `do_read_begin()` had no refusals so the question never
  came up, and `LOAD` aborts before its peek — but `LOAD` moves the live config
  and this does not. A read that changes nothing must not cost a host the 41
  chunks it already has. This is now pinned in `mock.ts` and in `selftest`,
  because it is the kind of thing that would otherwise be re-decided by
  accident.
- **The console got `d <n>` too.** Two hundred-odd bytes, and it makes the read
  path verifiable on hardware with nothing but `tio` before any host code
  exists. Bare `d` is byte-for-byte what it was: that output has to stay a
  re-typable picture of the running config.

On the app side the shape that fell out is one field, not a third buffer:

- **`session.target` is live or a slot, and `working` stays just bytes.**
  Bindings, Macros and Backup never learned about slots at all — only
  `#readTarget()` and `writeToDevice()` pick a verb. Backup became per-slot for
  free.
- **`dirty` had to stop meaning "you typed something".** It means "the target
  does not hold what is on screen", which makes an empty slot dirty from the
  moment it is targeted — and that is what lets one button create a slot from a
  seed nobody edited. The old short-circuit on a null baseline would have
  disabled Write in exactly that case.
- **An empty slot seeds blank.** Not the live config: a new profile that is
  silently a duplicate of the running one is easy to write back without
  noticing, and a MIDI-only profile would start by deleting sixteen hex-digit
  bindings. Not the compiled defaults either, and that one is a constraint
  rather than a taste — the app has no copy of the firmware's table, `mock.ts`
  is explicitly forbidden from standing in for one, and `DEFAULTS` is the only
  source but reloads the live config to produce them. Blank costs no round trip
  at all, since there is nothing in an empty slot to read.
- **A device slot switch is now followed rather than reported, when live and
  clean.** A banner whose only sensible answer is "re-read" is a worse version
  of re-reading. With edits on screen it is still the banner, and under a slot
  target it is neither — the bytes being edited did not move. The policy lives
  in `refreshStatus()` alone; it used to be half in `#pollOnce()`, and half of
  it firing is worse than none.
- **Writing the slot the board is running never loads it.** Flash moves, RAM
  does not, and the app says so with a button rather than paying
  `config_changed()`'s dropped keys and silenced notes on the user's behalf.

Costs, measured against the previous commit: +528 bytes of flash, no RAM. The
config is untouched — no format change, no migration, every saved slot and every
`.detent` backup still valid.

## Next milestones

The full staged plan is in `roadmap.md`, and every step of it has now landed in
software. What remains is hardware verification of step 7 — the list is in
`tasks.md` — and then the post-v1 items: a polled input-state verb for live key
highlighting, a distinct PID, and firmware update from the app.
