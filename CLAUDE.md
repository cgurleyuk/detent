# CLAUDE.md

## What this is

Firmware for `detent`: a custom 4x4 macro keypad with two rotary encoders on an
RP2040. What exists today is a usable macro pad *and* MIDI controller whose
behavior is a pure function of one serializable config struct — keycodes,
consumer usages, macros, MIDI notes and CCs, in two switchable binding layers.
That config lives in flash, in four profile slots, and is editable and saveable
two ways: from the CDC console, which also reports input events, dumps the
config, flips the mode, and can reset the device; and from the host over a
config protocol on a second HID interface.

That protocol has two clients, and neither hand-copies the firmware's constants:
`app/`, a browser-based configurator over WebHID, and `scripts/detent_proto.py`,
the reference implementation and permanent test harness. Both read
`protocol/constants.json`, which is generated from the headers.

The tree: `firmware/` (the RP2040 code and its build), `protocol/` (generated
wire constants), `app/` (the configurator), and `scripts/` at the root
because it serves both.

## Project knowledge (read these)

- `firmware/NOTES.md` — SDK and hardware facts that cost time to establish;
  read before touching the build system
- `protocol/README.md` — why the wire constants are generated
- `app/README.md` — how to run the app, and Svelte 5 in five minutes

## Build

```sh
./scripts/check.sh                          # both presets + size report
cd firmware && cmake --preset dev && cmake --build --preset dev
```

The firmware tree lives under `firmware/` so the desktop app can sit beside it,
which means `CMakePresets.json` is there too and a bare `cmake --preset` must be
run from `firmware/`. `scripts/check.sh` stays at the root and cd's in itself,
because it drives more than one tree.

First configure downloads ~330 MB into `firmware/.deps/` and builds picotool; it
also re-configures itself once (picotool's `picotoolForceReconfigure`, by
design). Artifact: `firmware/build/dev/detent_fw.uf2`.

There is no `PICO_SDK_PATH` here and there are no submodules — `CMakeLists.txt`
fetches pico-sdk 2.3.0 via `pico_sdk_import.cmake`.

Moving the firmware tree invalidates the generated CMake trees inside
`.deps/` — their `CMakeCache.txt` records absolute paths, and configure fails
with "is different than the directory where CMakeCache.txt was created". Delete
`.deps/*-build` and `.deps/*-subbuild` and reconfigure; the `-src` clones and the
installed `picotool/` survive a move, so the ~330 MB fetch is not repeated.

## Run

Flash: hold BOOTSEL (or send `b` on the console) and copy the UF2 to `RPI-RP2`.
The SDK-built picotool has `PICOTOOL_NO_LIBUSB=1` and cannot talk to devices.

Console: `tio /dev/ttyACM0`, or PuTTY on Windows (it asserts DTR by default).
Not `cat` — the firmware gates output on DTR, which `cat` does not raise. Note
the board does not reach WSL2 without usbipd-win, and never open the port at 1200
baud unless you want BOOTSEL.

Commands are line-based (Enter-terminated) and the console echoes what you type:
`?` help, `s` state, `d [n]` dump config, `m` cycle mode, `r` reset, `b` BOOTSEL;
`slots`, `save [n]`, `load <n>`, `use <n>`, `name <n> <text>`, `erase <n>`,
`defaults`; `set mode|ch|vel|ccrel <v>` and `bind <mode> <input> <spec>`. Edits
are live immediately and lost on power-cycle until `save`. A `<spec>` of
`slot <n|next|prev>` binds profile switching to an input — the same thing `load`
does, so it is RAM-only and leaves the boot slot alone; the console prints a
`slot -> ` line whenever a key moves it. `d <n>` dumps what a *slot* holds
without loading it, and says so; bare `d` is unchanged, because that output has
to stay a re-typable picture of the running config.

Host protocol: `./scripts/detent_proto.py hello|dump|bind|save|selftest` (needs
`pip install hidapi`, and a udev rule on Linux — both in the script's docstring).
`selftest` is the test for the wire contract and should stay passing; its
`--destructive` half does the round trip on an empty slot, or on `--slot n`,
which it backs up and restores.

`bind` numbers are decimal or explicit `0x` — never octal, never bare hex. `d`
prints specs in exactly the form `bind` parses, and that round-trip is a
property to preserve: if `print_action()` gains a label or drops a `0x`, the
dump stops being re-typable.

## Architecture

Paths in this section are relative to `firmware/`, so `src/main.c` on disk is
`firmware/src/main.c`. Everything outside this section is relative to the repo
root as usual.

Single core, single `for(;;)` loop in `src/main.c` with two rate gates, no
interrupts and no timers:

- `encoder_poll()` every 250 us — fast enough that a hard flick cannot outrun it
- `matrix_scan()` every 1 ms
- `actions_task()` every iteration — input edges looked up in the active layer
  of the config and turned into HID/MIDI intent, plus one step of the macro
  player, never prints
- `hid_task()` every iteration — one report, diffed against the last the host
  accepted, paced by the IN endpoint, never prints
- `midi_task()` every iteration — one queued message out, host-sent MIDI drained
  and discarded, never prints
- `proto_task()` every iteration — at most one host config request answered,
  never prints
- `console_task()` every iteration

Scanners never print. They push into a 64-entry ring (`src/events.c`) that
`console_task()` drains, because `stdio_usb_out_chars` can block for up to 500 ms
when a connected host stops reading. That is also why nothing runs in interrupt
context: `printf` from an IRQ would deadlock on the stdio mutex.

The one IRQ in play is SDK-owned: `pico_stdio_usb` services `tud_task()` from a
low-priority interrupt. *Our* code still never runs in interrupt context.

Hardware description lives in exactly two places: `boards/detent.h` (flash,
platform — consumed by the SDK before `project()`) and `src/board_pins.h` (pins,
timing, and **which board this is**). USB identity lives in
`src/usb_descriptors.c` (descriptors) and `src/detent_tusb_config.h` (TinyUSB
config).

`board_pins.h` is also where boards differ. `BOARD_MODEL` / `BOARD_NAME` name
the board and `BOARD_HAS_*` say what is populated on it; both go out in
`proto_info_t` so a host draws the board in front of it. The live example is
`BOARD_HAS_ENC_SW`, which is 0 on rev A: switchless encoders in the EC11
footprint, switch pads unrouted. The **config keeps its `enc_sw` table anyway**
— deleting 16 bytes at offset 168 moves the settings block, the reserved bytes
and the whole macro pool, which is a format bump and a migration paid to remove
something the next board probably wants back. So the bytes stay, the console
still dumps and binds them (`d` has to stay a complete, re-typable picture), and
`PROTO_CAP_ENC_SW` is what tells the app not to draw a control nobody can press.
Note the asymmetry that makes this necessary: `ENC_COUNT` says how many
encoders the config has *room* for, never how many have switches.

Capabilities are the cheap axis of a second board; geometry is the expensive
one. `CONFIG_KEYS` and `ENC_COUNT` size the binding tables, so different
geometry means a different config layout and a per-board `constants.json` —
see `protocol/README.md`.

Behavior lives in `src/config.c` — the compiled default table (one per binding
layer, and the only place to edit to change what a key does *by default*), plus
the policy around the RAM copy: where it comes from at boot and what happens
when something rewrites it. `src/config.h` defines the struct and is also the
flash payload and the protocol payload: keep it free of SDK includes, POD,
naturally aligned, and under 4096 bytes, and let the `static_assert`s at the
bottom catch anything that moves. **Layout changes now cost a migration** — a
bump invalidates every saved slot, and every host client has to move in the same
commit. The mechanical half of that is one command: regenerate
`protocol/constants.json` (see below), which `check.sh` will otherwise fail on.
`config_validate()` is the semantic layer under all of this: it *rejects* rather
than clamps, because byte-identical write-then-read is what the desktop app will
be built on. Two cell shapes live here and they are **not** the same width:
`action_t` is 4 bytes, `macro_step_t` is 6. The extra `arg16b` belongs to
`MACRO_DELAY` alone — non-zero makes the wait a random draw from
`[arg16, arg16b]`, re-rolled every play — and must be zero on every other op,
which `config_validate()` enforces so the field stays clean for whatever wants
it next. Anything walking the macro pool by hand must use the step stride.

`src/storage.c` is the only file that touches flash, and it is bytes only: no
policy, no printing, no idea what a config means. `src/storage.h` is a second
wire format and follows `config.h`'s rules for the same reason. Four slots plus
a directory sector live in the top 32 KB; one sector per slot, so a save is one
erase plus one program through `flash_safe_execute()`.

`src/hid.c`, `src/midi.c` and `src/rawhid.c` are transport only — no policy, and
the only three files that call TinyUSB, always with interrupts masked. Policy
lives in `src/actions.c`: it owns the active mode, latches each action at press
time (with the MIDI channel it used) so the release edge cannot disagree with
the press, and runs the macro player. Mode changes go through
`actions_set_mode()` and nowhere else — a switch has to release what the
outgoing layer was holding: keys, sounding notes, and the owed 0 of any held CC.
The mode **survives** a config reload rather than being re-seeded from
`default_mode`, which is therefore the boot mode and nothing more: `ACTION_SLOT`
would otherwise drop the player out of the MIDI layer mid-set, and `load`,
`defaults` and a host APPLY have no reason to differ from it.

`proto_info_t` grows by appending past `board_id`, never by inserting: a host
built against the older layout then reads every field it knew at the offset it
knew it at, which is why the board description cost no `PROTO_VERSION` bump. A
client must treat a short payload as "unknown model, nothing optional" rather
than throwing.

`src/proto.c` is the protocol's policy, the way `config.c` is storage's. It is a
second front end onto the same seam the console edits through, not a second path
into the config. `src/proto.h` is a third wire format after `config.h` and
`storage.h`, under the same rules. Two invariants worth keeping: nothing is
applied before a *commit* verb, so every way a transfer can end badly costs
nothing; and `rawhid_rx_frame()` runs in `tud_task()` context, so it copies and
returns — printing there deadlocks against the stdio mutex.

There are two commit verbs, not one, and the pair is the point.
`SLOT_READ_BEGIN` stages a *stored* slot through `storage_slot_peek()` and
`SLOT_WRITE` commits the staging buffer into a slot's flash, so a host can edit
the profile in slot 2 while the board goes on playing slot 0. `SLOT_WRITE` is
deliberately a sibling of `APPLY` rather than something layered on it — same
CRC, same `config_validate()`, same `config_fault_t` — and deliberately not
`config_save()`, which moves `active_slot` onto the slot it wrote. Neither verb
calls `config_changed()`, and neither needs to: the actions layer holds pointers
into the *live* config, and not one byte of it moved. Both were **appended**, so
they cost no `PROTO_VERSION` bump — that is what `proto.h`'s "appending a
command does not need a bump" was written to buy. Refusal order is contract:
slot, then staged-ness, then the flash gates. And unlike every other
buffer-seizing verb, `SLOT_READ_BEGIN` refuses *before* it seizes — a read that
changes nothing must not cost a host the chunks it already has.

Anything that writes the active config does it through `config_mutable()` and
must then call `config_changed()`, which re-stamps the header and calls
`actions_config_changed()`. That is not optional: the macro player holds a
pointer *into* the live config across main-loop iterations, so a reload has to
stop it, and every latched binding and sounding note has to be released. That
makes a reload survivable, not free — so every verb that moves the config
(`apply`, `load`, `defaults`, and the flash verbs) refuses while anything is
held, via `actions_input_idle()`. `ACTION_SLOT` is the one path that cannot ask
that question — it fires with a key held by definition — and does not need to:
it loads rather than writes, so there is no interrupts-off stall to strand a
report, and `config_changed()` is exactly what makes the swap survivable. It
does mean a config is memcpy'd over `config_active()`'s buffer from inside
`actions.c`'s own dispatch, so any other edge in that scan lands on the incoming
profile.

## The wire constants (`protocol/`)

Paths below are from the repo root again.

Host clients do not hand-copy the firmware's constants. `protocol/gen_constants.c`
is a host program that `#include`s the real `config.h`, `storage.h`, `proto.h`
and `usb_ids.h` and prints every constant, `sizeof` and `offsetof` as JSON, so
the numbers come from the compiler rather than from a person reading a header.

- `./scripts/gen_constants.sh > protocol/constants.json` regenerates it.
- `check.sh` regenerates to a pipe and diffs, and fails on any difference.
- `protocol/constants.json` is **committed**, so clients work with no C
  toolchain — which is exactly why the drift check has to exist.

`src/usb_ids.h` is a fourth host-parsable header, under `config.h`'s rules, and
exists only because VID/PID, the interface numbers and the config interface's
usage page were previously locked inside `usb_descriptors.c` behind TinyUSB. The
definitions moved; the `static_assert`s that tie them to TinyUSB and the SDK
stayed in `usb_descriptors.c`, where those headers exist.

What is deliberately *not* generated: the `bind` grammar (`parse_action` /
`format_action`). That is control flow, not data, and stays reimplemented per
language, pinned by a `parse(format(cell)) == cell` round-trip over every valid
cell instead.

## The app (`app/`)

A static Vite + Svelte 5 + TypeScript bundle talking to the board over WebHID.
`npm run dev`, `npm test`, `npm run typecheck`; `check.sh` runs the last two and
skips them cleanly when `node_modules` is absent, because the firmware must stay
buildable with no JavaScript toolchain.

- **`proto/transport.ts` is the seam.** Frames in, frames out; nothing above it
  knows what a browser is. That is what makes `proto/mock.ts` possible and what
  keeps a native build a matter of one new implementation.
- **`proto/mock.ts` is worth as much as the UI.** The device's state machine in
  TypeScript, every refusal in the order `proto.c` produces it. Its known limit:
  it shares `crc32.ts` and `validate.ts` with the client, so the contract test
  cannot catch either diverging from the firmware. Published CRC vectors and
  hand-transcribed fault offsets cover those; past that it takes hardware.
- **The config stays bytes.** Held as the 3288 bytes the device sent and patched
  in place, never rebuilt — same rule as `detent_proto.py`, same reason.
- **`Cell` is a binding, `Step` is a macro step, and they have different
  strides.** They were one type through config v2. A shared `CELL_SIZE` applied
  to the macro pool drifts a step further out with every slot, and `locate()`
  getting it wrong means an `ERR_INVALID` highlights the wrong cell. `Step`'s
  `arg16b` is optional and absent means zero, matching `MS_TAP` and friends on
  the firmware side.
- **The board says what to draw, not the config.** `session.hasEncSw` reads
  `board_caps` from the handshake, falling back to `BOARD_HAS_ENC_SW` when
  nothing is connected so that editing a backup offline still draws the right
  board. `Keypad` hides the press row on that, but `cells.ts` keeps `sw` in
  `TABLES` and in `locate()` — the bytes are still there, `validate.ts` still
  walks them, and an `ERR_INVALID` that lands at 168..183 has to resolve. This
  is the affordance going away, not the data: a config that carries `sw`
  bindings is still read, still written back untouched, and still reachable
  from the console's `bind`.
- **`$state.raw` for the config buffers, not `$state`.** Every edit copies,
  patches and reassigns; the reassignment is what the UI reacts to. In-place
  mutation would notify nothing.
- **Explicit write, never auto-apply.** There is no partial-write verb, and
  every APPLY runs `config_changed()`. `READ_BEGIN`'s single-frame CRC is the
  drift check against console edits, and it runs before every write — which is
  why it has to stay *before* `WRITE_BEGIN`, since under a slot target it is a
  buffer-seizing `SLOT_READ_BEGIN`.
- **`session.target` is what the editor points at**, live or one slot, and it is
  the only thing that knows. `working` is just bytes, so Bindings, Macros and
  Backup are all target-agnostic; only `#readTarget()` and `writeToDevice()`
  pick a verb. Two consequences worth knowing before touching either: `dirty`
  means "the target does not hold what is on screen", not "you typed
  something" — which is why an empty slot is dirty from the moment it is
  targeted, and how the write button can create one from a seed nobody edited;
  and an empty slot is seeded **blank** (`config/blank.ts`), not from the live
  config — a new profile that is silently a duplicate of the running one is easy
  to write back without noticing. Not the compiled defaults either, and that is
  a constraint rather than a preference: this app has no copy of them, and
  `DEFAULTS` would reload the live config to produce them. `blank.ts` duplicates
  `config.c`'s settings block (velocity 100, not 0, or the first note bound is
  silent) and nothing checks that, because the firmware does not put its
  defaults on the wire.
- **A device slot switch is followed, not reported — but only when live and
  clean.** With edits on screen it is still the drift banner, and under a slot
  target it is neither: the bytes being edited did not move. The whole policy
  lives in `refreshStatus()`; `#pollOnce()` deliberately no longer compares
  `activeSlot` itself, because half of it firing is worse than none. Two things
  that path must keep: `#serialize` chains on a promise the caller is part of,
  so a `#run` inside a `#run` waits on itself — it stays flat; and the poll runs
  `#run(…, quiet)` so it never sets `busy`, which means "the user is waiting on
  something", not "a frame is in flight". A poll that claimed `busy` disabled
  every control once a second, and disabling a `<select>` closes its open
  dropdown — so the target list vanished as you reached for it.
- **Writing a slot the board is running never loads it.** Flash moves, RAM does
  not, and `staleActive` says so with a button. Loading runs `config_changed()`,
  which drops held keys and silences sounding notes; that is the user's call.
- **`validate.ts` mirrors `config_validate()` exactly**, including the order
  checks run in, because the offset it reports has to be the offset the device
  would report. The device stays the authority; an `ERR_INVALID` offset goes
  back through `cells.locate()` to highlight the cell.
- **Releasing is promoting `main` → `production`.** That push runs
  `.forgejo/workflows/production.yml`, which gates on `npm test` and
  `typecheck`, builds, and syncs `app/dist/` to `s3://zeptoblog.com/detent/`.
  The bucket belongs to the blog, whose own sync excludes `detent/*`, so
  neither deploy deletes the other's files. `base: "./"` in `vite.config.ts` is
  what lets the bundle live under a subpath at all. There is one live version:
  a config-version bump makes the page refuse every board still on older
  firmware, until versioned paths exist.
- Svelte's version is pinned exactly, and `typescript` is held at 6 because
  `svelte-check` has no TypeScript 7 peer range yet — without `svelte-check`
  nothing type-checks the `.svelte` files.

## Conventions

- C11, snake_case, 4-space indent, `#ifndef DETENT_<FILE>_H` guards.
- Comments carry the *why*, especially anything that looks arbitrary: settle
  delays, poll rates, and every non-obvious CMake or board-header line should say
  what breaks without it.
- Explicit source lists in `CMakeLists.txt`, never globs.
- `-Wall -Wextra -Wshadow`, no `-Werror`: SDK and TinyUSB sources compile into
  our target and inherit our flags.
- Commit messages: single line, no Co-Authored-By trailer.
