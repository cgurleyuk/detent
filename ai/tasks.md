# tasks

Firmware paths here are relative to `firmware/`, where the tree moved to make
room for the desktop app.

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
- Desktop configurator (roadmap step 7): the repo restructured to `firmware/` +
  `protocol/` + `app/`, and a static web app over WebHID. Three things landed
  under it that are worth more than the UI:
  - **`protocol/`**: `gen_constants.c` includes the real headers and prints
    every constant, `sizeof` and `offsetof` as JSON, so no client hand-copies
    them. `check.sh` fails on drift. `detent_proto.py` was ported onto it first,
    which deleted its "Mirrored from the firmware" block. `src/usb_ids.h` is a
    fourth host-parsable header, extracted so VID/PID, the interface numbers and
    the config usage page stop being locked inside `usb_descriptors.c`
  - **`app/src/proto/mock.ts`**: the device's state machine in TypeScript, every
    documented refusal in the order `proto.c` produces it. The whole UI is
    developable and testable with no board, and the contract test runs the TS
    client against it through the same assertions `selftest` makes
  - **The app**: connect, read, edit bindings, macros, slots, backup/restore. A
    local working copy with an explicit write, because every APPLY runs
    `config_changed()`. `READ_BEGIN`'s CRC is the drift check against console
    edits. An `ERR_INVALID` offset is inverted back through `cellOffset()` to
    highlight the exact cell

- Board identity, and rev A losing its shaft switches. The question left open
  below is answered: **rev A does not have them.** The encoders populated are
  switchless in the EC11 footprint and the board never routed the switch pads,
  so GPIO 10 and 13 are unconnected. What that cost:
  - `board_pins.h` gained `BOARD_MODEL` / `BOARD_NAME` / `BOARD_HAS_ENC_SW` and
    lost the two SW pin numbers. `encoder.c` compiles the debounce out entirely
    and `encoder_switch()` does not exist on a switchless board, so no caller
    can silently read "up" forever
  - **The `enc_sw` cells stayed.** Removing 16 bytes at offset 168 moves the
    settings block, the reserved bytes and the macro pool: a config v4 and a
    migration, paid to delete something rev B probably wants back. The console
    still dumps and binds them
  - `proto_info_t` gained `board_model`, `board_caps` (`PROTO_CAP_ENC_SW`) and
    `board_name`, appended past `board_id` so nothing moved and
    `PROTO_VERSION` did not bump. A short payload reads as "unknown model,
    nothing optional"
  - The defaults moved the mode toggle onto `r3c3` in **both** layers. It had
    been enc1's switch, which on this hardware would have left the console's
    `m` as the only way out of the MIDI layer. Macro 0 lost its default binding
    to make room
  - The app hides the press row on `board_caps`, and says so when a config
    carries `sw` bindings the board cannot reach

## Next (on hardware)

- Bring-up pass: all 16 keys report the right `rXcY`, no ghosting with 2-3 keys
  held in an L, both encoders track a fast flick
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
- ~~Press both encoder shafts and watch the console for `ENC SW` events —
  records whether the switches physically exist.~~ Answered: rev A has none.
  The bindings, the pin numbers and the scan are gone; the config cells are not

Step 3 (config as data + macros):

- `d` dumps the default table and matches `src/config.c`
- `r3c3` cycles the mode. For the macro test, `bind 0 r0c0 macro 0` first: it
  types `detent` + Enter once per press, no repeat while held, no stuck
  modifiers — and the repeated `t` proves steps are not being coalesced
- Hold a key *while* the macro plays: both appear, the macro is not starved,
  everything releases cleanly
- Mash the key you bound macro 0 to: macros queue and play in order; overflow
  shows in `s` as a drop count rather than hanging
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
  numbers (48..62 — `r3c3` is the mode toggle), and the notes sound in a DAW
- enc0 and enc1 move CC 16 and CC 17, both directions, and the value stops at 0
  and 127 rather than wrapping
- **The latch test:** hold a key in mode 1, flip the mode with `r3c3` while it
  is held, then release. No stuck note in the DAW, no stuck key on the host, and
  `s` shows nothing held. (This used to be enc1's switch, and it is a weaker
  test now — the toggle is itself a matrix key, so it shares the scan with the
  key being held. Hold a *different* key than the one you flip with.)
- Same test the other way: hold a key in mode 0, flip, release — no stuck key
- Flick an encoder hard in mode 1: CC messages keep up and stop promptly when
  the knob stops (the pending clamp still applies)
- Unplug the DAW / close the MIDI port, keep playing, reconnect: the board never
  hangs, `s` shows the drop counter moving, and no stale backlog plays out on
  reconnect
- Regression: mode 0 still types hex digits with no terminal attached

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
- Trigger a macro and `load 0` while it plays: the macro stops cleanly, `s`
  shows it idle, and no modifier is stuck on the host
- Mode 1, hold a key that sounds a note, then `load 0`: the DAW gets its Note Off
- `save 0` fifty times: `seq` climbs in `slots` and the console, HID and MIDI all
  still work — the repeated ~50 ms interrupts-off stalls must not wedge USB
- `erase 0`, power-cycle: back to compiled defaults, still enumerates

Step 6 (config protocol):

Verified on hardware 2026-08-16, over WSL2/usbipd, with `detent_proto.py`:
enumeration (7 interfaces, keyboard endpoint still 16 bytes, reset still at 3,
MIDI pair intact); handshake and board ID; a 41-chunk read whose CRC matches the
host's `binascii.crc32` byte for byte; `selftest --destructive` 35/35, every
refusal landing on the right status and the right offset; write + apply + read
back byte-identical, with exactly one byte moved; a macro slot rewritten over the
wire; four frames pipelined with no reply in between, all four answered, zero
dropped; 200 consecutive full reads, all identical and CRC-clean, 8200 frames
with none dropped.

Flash, on a scratch slot that was backed up and restored: `save` advances the
write counter and reads back byte-identical after a `defaults` has wiped RAM in
between; `erase` empties a slot; `use` leaves the boot slot where it found it;
50 consecutive saves in 2.7 s -- 50 erase+program cycles, each stalling the world
~50 ms with interrupts off -- left the device answering and the slot readable.

With a key physically held: `save` / `erase` / `name` / `load` / `defaults` /
`apply` all answered `ERR_BUSY`, no slot's write counter moved, and the live
config was untouched. Staging a whole config while held is allowed on purpose --
only `apply` refuses, so a host can prepare a write and commit it the moment the
board goes idle.

**The roadmap's "done when" is met:** a key reconfigured from the host, typing
the new character with nothing reflashed, and surviving a power cycle after
`save` -- both confirmed at the keyboard by hand, on the Windows side, since a
board attached to WSL cannot type into Windows apps.

Still open. Nothing here is blocked on the protocol; each needs a DAW, a Windows
session, or a deliberate interruption:

- **The sustain test**, and the only exercise anywhere of the `release_all()` CC
  fix and the `held_ch[]` channel latch: this used to hold enc0's shaft switch,
  which rev A does not have. `bind 1 r0c0 cc 64 127` first, then in mode 1 hold
  that key (a DAW should see CC 64 = 127), and *while still holding it* type
  `load 1` on the console. CC 64 = 0 must arrive, on the channel the press used.
  Before commit `055907f` it never did and the pedal hung forever. Note this cannot go through
  the protocol's `apply`, which refuses while anything is held -- the console's
  `m` and `load` are the ungated paths, and are what the fix protects
- **The latch test:** hold a key in mode 1, flip layers with the console's `m`,
  release. No stuck note, no stuck key, `s` shows nothing held
- Console, `s` / `r` / `b`, the 1200-baud touch and `picotool reboot` all still
  work: the reset interface must still be number 3
- On Windows: keyboard, MIDI and the reset interface still bind as before, and
  the config interface appears as a plain HID device with no driver prompt. This
  is the fourth interface layout under 2e8a:000a — expect to uninstall stale
  entries first (Device Manager, show hidden devices)
- On Windows **without** administrator, `detent_proto.py hello` finds the config
  interface and *skips* the keyboard interface rather than failing on it
- Round-trip the two front ends: the console's `d` and `detent_proto.py dump`
  agree line for line, and a cell pasted from either into the console's `bind`
  leaves both unchanged
- Kill the harness mid-write (Ctrl-C between chunks), then `hello` and a full
  write: it succeeds, and the config was never half-applied. Same after an
  unplug/replug mid-write, with `hello` showing the transfer idle
- **Stress:** the 200-read loop again while typing on the board and turning both
  encoders — the automated run proved the frames, not the coexistence
- Regression: with the harness idle but the device open, mode 0 still types hex
  digits with no terminal attached, a bound macro still plays, both encoders
  still move volume and track, mode 1 still sounds notes in a DAW, and every
  step-5 console command behaves as it did

Step 7 (desktop configurator):

Nothing here has run against hardware yet. Everything below is what the
simulated device cannot answer — the mock proves the client and the contract
agree with each other, not that either agrees with the board. `npm test` is
169 assertions and `selftest` is unchanged and still the wire-contract test.

- **The roadmap's "done when":** open the app in Chrome, connect, change a key's
  action, Write to board, and type on the board to get the new character. Then
  Save to a slot, power-cycle, and find it still there
- The device chooser: the board appears, and picking it opens the *config*
  interface rather than the keyboard. On Linux this needs the same udev rule
  `detent_proto.py` documents — Chrome opens hidraw too
- On Windows, in Chrome or Edge, **without administrator**: it connects, and no
  driver prompt appears
- On macOS: it connects. The usage-page filter is what should carry this, since
  IOKit does not expose interface numbers
- Round-trip the three front ends: the app's bind-command export, the console's
  `d`, and `detent_proto.py dump` must agree. The TypeScript and Python clients
  were already checked against the same 2264-byte file off-hardware and produced
  identical dumps; this is the same check with the board as the source
- Save a `.detent` file from the app and write it back with
  `detent_proto.py write <file> --apply`. Same bytes, no conversion — if that
  ever needs a converter, the format has gone wrong
- **The busy path:** hold a key, then Write to board. It must say the board is
  busy in words, keep the edit, and change nothing. Same for every slot action
- **The drift path:** with the app open, type `bind 0 r0c0 key 0x1e` at the
  console, then edit something in the app and write. It must refuse, offer to
  re-read, and not discard the console's edit unless told twice
- Unplug the board with the app open: it must report the loss rather than hang,
  and reconnect cleanly afterwards (HELLO resets the transfer unconditionally)
- Kill the browser tab mid-write: the board must be untouched, because nothing
  is applied before APPLY. `detent_proto.py hello` afterwards shows the transfer
  idle
- A macro edited in the app fires correctly on the board, including a `wait`
  step — the one thing the console cannot edit at all
- Timing: `SAVE`/`USE`/`ERASE`/`NAME` each stall the board ~50 ms with
  interrupts off. The client allows 1500 ms; confirm that is enough in practice
  and that nothing in the UI reads as hung during one

Random waits in macros (config v3):

Nothing here has run against hardware either. `./scripts/check.sh` is green --
both presets build, `constants.json` matches the headers, and the app is 194
assertions and zero type errors -- but every check below is one the mock cannot
answer, starting with the migration itself.

- **The migration.** Flash the new UF2 onto a board with saved slots. Every slot
  fails its version check, so the board boots the compiled defaults and says so;
  `slots` still lists them as present. Re-save what should survive, and confirm a
  power-cycle brings back the re-saved config rather than the defaults
- `detent_proto.py selftest --destructive` — the wire contract at 3288 bytes and
  59 chunks per transfer, including the new "a random wait survived the round
  trip" check. It rewrites the target slot and puts it back
- **The feature itself:** in the app, build `tap a` / `wait 200 to 2000` /
  `tap b` in a slot, bind a key to it, write to board. Firing it repeatedly must
  give a visibly different gap each time, always inside the range. Twenty random
  waits in one macro, timed twice by hand, must give two different totals
- Clear the upper box and confirm the wait goes back to exact — the same key,
  the same gap every time
- Read the config back after writing one and diff it against what went out:
  byte-identical, `arg16b` included
- **The busy path through a long wait:** fire a macro with a two-second random
  wait and, while it is in flight, hold a key and try to write. The board must
  say it is busy; the console must keep echoing through the wait; `s` must show
  the macro playing
- Point the app at firmware that predates the bump, and `detent_proto.py hello`
  at the new firmware from an old checkout. Both must refuse at the handshake,
  naming the config version
- Load a `.detent` backup saved before the bump: one sentence about the size,
  nothing partially applied
- The console's `d` still prints macro slot lengths correctly. It walks a typed
  `cfg->macro[s][n]`, so the compiler moved its stride for it — unlike
  `detent_proto.py`, which walked raw bytes with a literal 4 and had to be told

Profile switching from a key (ACTION_SLOT):

Nothing here has run against hardware. `./scripts/check.sh` is green -- both
presets build, `constants.json` matches the headers, and the app is 197
assertions and zero type errors -- but the mock cannot answer any of the
questions below, because every one of them is about a config being swapped
underneath a running scanner rather than about the wire.

- **The round trip.** `bind 0 r3c3 slot next`, then `d`: the dump prints
  `slot  next`, and that line pastes back after `bind 0 r3c3` unchanged. Same
  for `slot prev` and `slot 2`, and the same three lines out of
  `detent_proto.py dump`
- **The feature itself:** one key walks 0 → 1 → 2 → 3 → 0, a key bound to
  `slot 2` jumps straight there, and `slots`, `s` and `d` all agree afterwards.
  The console prints one `slot -> ` line per switch, and *not* a second one
  after a typed `load`
- **Empty slots are skipped.** `erase 1`, then confirm `next` from slot 0 lands
  on 2 rather than stopping
- **One loadable slot is a no-op.** Erase all but one: `next` does nothing at
  all -- no released keys, no console line, no glitch
- **From the compiled defaults**, with `d` reporting "defaults", `next` lands on
  the lowest valid slot and `prev` on the highest
- **The held-key path**, which is the one the whole design turns on: hold a key
  bound to `key`, press the slot key, release the first -- no stuck keycode.
  Repeat in the MIDI layer with a note held, and again with a held CC, watching
  for a sustain that never lifts
- **Mid-macro:** fire a long macro, switch profile during it. The macro aborts
  and no modifier is left down
- **On a detent:** bind `next` to an encoder and spin it hard. One switch per
  detent, and no phantom detent in the opposite direction when it stops -- the
  `pending[i] > 0` re-test in `actions_task()` is what is being tested
- **Mode preservation**, which changed for everyone and not just this action: in
  the MIDI layer, switch to a profile whose `default_mode` is HID and confirm
  the board stays in MIDI. Then confirm a typed `load`, a `defaults` and a host
  APPLY all leave the layer alone too
- **Timing.** Measure a switch. `storage_slot_peek()` CRCs the full 3288-byte
  payload bitwise, `config_validate()` walks it again and the memcpy is a third
  pass, so this is ~1-2 ms rather than the sub-millisecond a load looks like --
  longer than the 1 ms matrix gate and four to eight encoder polls. Positions
  are absolute so a skipped poll is recoverable, but confirm a hard flick across
  a switch loses no detents. `storage.c`'s "only ever on an explicit save or
  load" comment is now stale and should say so
- **The app notices.** With the app connected, press the slot key: within a
  second the app *follows* the board onto the new profile — or, with unsaved
  edits on screen, names the slot in the drift banner instead of the write path
  later reporting a generic drift

Editing a slot without loading it (`SLOT_READ_BEGIN` / `SLOT_WRITE`):

- **`d 1` while running slot 0.** The dump prints slot 1's bindings, says
  "stored; not loaded", and `s` confirms the board is still on slot 0. No mode
  gets a `<- active` marker, because that is a fact about the board
- **`detent_proto.py selftest --destructive` stays green**, including the new
  half: flash moved and the live config did not, across a real 50 ms flash write
- **`--slot` on the CLI.** `read --slot 1 -o p.detent`, then
  `write p.detent --slot 2`, then `dump --slot 2` — byte-identical, and `hello`
  still reports the same `active_slot` throughout
- **In the app**, pick a slot in the write bar, rebind a key, write. The board
  keeps typing the old binding; `load 1` at the console and the new one types
- **Writing the running slot** raises the "still running the copy it loaded"
  banner, and **Load it now** picks it up
- **Hold a key and write to a slot** → the busy banner, and `slots` shows the
  write counter did not move

## Later (staged plan in roadmap.md)

- Install picotool with libusb so `picotool load` / `reboot -f -u` work
- **Live key highlighting.** Needs firmware: a polled `PROTO_CMD_INPUT_STATE`
  returning the matrix bitmap and encoder deltas, *not* a pushed event, so that
  "no unsolicited device frames ever" stays true
- A distinct PID (pid.codes, VID `0x1209`), so filters and udev rules stop
  matching every other Pico
- Publishing the app to GitHub Pages, if handing someone a URL is ever worth the
  version-skew story it brings
- Firmware update from the app
