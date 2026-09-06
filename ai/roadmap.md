# roadmap

The staged path from bring-up firmware to a fully configurable board with a
desktop configurator. Agreed 2026-08-14.

Organizing principle: **the keymap-as-data model (step 3) is the load-bearing
decision.** Flash persistence, the wire protocol, and the desktop app are each a
thin layer over the same config struct. The plan reaches "macros work" quickly
(steps 1-2), but makes the config *data* early, because that is what makes every
later step cheap. Every step leaves the board strictly more capable and usable.

Two things to resist, decided up front:

- Building the desktop app against a hand-wavy protocol "to see something on
  screen" — that ends with the config model designed in the app language and
  back-ported to C. The app comes last, over a proven protocol.
- Feature creep in the config model (layers, chords, every-QMK-feature). The
  struct covers what this device needs, with a version field so it can grow.

## Steps

### 0. Hardware bring-up (gating)

The "Next (on hardware)" list in `tasks.md`. Everything below assumes the
scanners are trusted — no point debugging HID reports if a key ghosts.

### 1. Composite USB device (CDC + HID), zero behavior change

Replace plain `pico_stdio_usb` with our own `tusb_config.h` and descriptor set:
the CDC console exactly as today, plus a HID keyboard interface that sends
nothing yet. This is the one structural, fiddly step (descriptors, keeping
DTR-gated stdio and the reset interfaces working); doing it with no functional
change means any breakage is known to be the descriptors.

**Done when:** console works as before and the OS enumerates a keyboard.

### 2. Keys type things — hardcoded keymap

A `const` keymap table (key → HID keycode + modifiers) and the report-building
loop; encoders as consumer-control (volume) for now. Deliberately boring layer
over step 1.

**Done when:** the board is a usable 16-key macro pad, hardcoded.

### 3. Macros and the config data model ← the design step

Define the config as a plain serializable struct: per-key action (keycode with
modifiers / macro sequence / MIDI note / mode switch), macro storage (sequences
of press/release/delay). Still compile-time initialized — but from here on,
firmware behavior is a pure function of that struct. Sketch the struct before
coding: it becomes the flash format *and* the protocol payload. Version field
from day one.

**Done when:** a key can fire a multi-key macro, and changing behavior means
editing one data table.

### 4. MIDI mode

Add the MIDI interface to the composite device (a descriptor extension, much
smaller than step 1). Encoders → CC, keys → notes, mode toggle (dedicated key
or console command). Mode and mappings live in the step-3 struct.

**Done when:** a DAW sees the encoders as CC input and modes flip at runtime.

### 5. Persistence — done

Write the config struct to the spare ~3.9 MB of flash: versioned header + CRC,
fall back to compiled defaults on mismatch. RP2040 gotchas live here — flash
writes must run from RAM with XIP quiesced; the no-interrupts main-loop design
makes this easier. Console gets `save` / `load` / `dump` commands.

**Done when:** a config change survives power-cycle.

Landed as **four profile slots** rather than one blob — the same machinery
indexed, plus a directory sector recording which one boots. One config was never
the interesting case for a board that is a macro pad in one mode and a MIDI
controller in the other. The console also had to grow arguments, so it is
line-based now, and it gained `set` and `bind` editors: without something that
mutates the active config at runtime, `save` could only ever have persisted the
compiled defaults.

### 6. Config protocol — done

Get/set config over the wire. Vendor HID reports on the existing HID interface
is the default choice (WebHID/hidapi-friendly, driverless on Windows). Four
verbs: read config, write config, apply, save. Tested with a throwaway
Python/hidapi script, not the real app — that script stays as the protocol test
harness forever.

**Done when:** a key can be reconfigured from the host without reflashing.

Landed on a **second HID interface** rather than vendor reports on the existing
one. The vendor-report plan does not survive contact with the hosts it was meant
to please: Windows and macOS both refuse user-mode access to a keyboard
collection, so a configurator would have had to reach the vendor collection
through per-collection device paths, and interface 2 has no OUT endpoint, so
every host-to-device frame would have ridden control-pipe SET_REPORT. A separate
interface with a vendor usage page costs one interface and two endpoints (768 of
3712 DPRAM bytes, from 640) and is what QMK/VIA raw HID already does, so hidapi
and WebHID need no persuading. It is appended at interface 6, which is what
keeps the pinned reset interface at 3 and the MIDI pair adjacent at 4/5.

The four verbs became fourteen: a version handshake the host must send first,
chunked read and write around one staging buffer, apply, abort, defaults, and
the six slot verbs the console already had. The slot verbs are one-liners over
`config.c` and `storage.c`, and step 7 needs every one of them.

Proven on hardware 2026-08-16: a key rebound from the host types the new
character with nothing reflashed, and survives a power cycle after `save`. The
one bug worth remembering was not in the protocol but under it — the transfer
reset itself whenever a response was in flight, because the "is a host there"
check was `tud_hid_n_ready()`, which also means "endpoint idle". The fix was to
delete the question: state now changes only in response to a request.

### 7. Desktop app

Windows first, macOS later. Pure UI over the proven protocol — framework choice
(Tauri/Qt/.NET/...) deferred until here because steps 3-6 fix all the
semantics. Lives in this repo: the app and firmware are two ends of one wire,
and a protocol change should be one atomic commit. Restructure to `firmware/` +
`app/` + `protocol/` at or before this step — cheapest before two trees are
active. (Split into a separate repo only if the app ever targets devices that
are not this one.)

**Done when:** a key's action can be changed from a GUI and saved to the board.

Landed as a **static web app over WebHID**, not a native one. Windows, macOS and
Linux are covered by one artifact with no installer, no code signing and no
notarization; the cost is Chromium-only, since neither Firefox nor Safari
implements WebHID. That trade was made deliberately, and the firmware had
already assumed it: `usb_descriptors.c` names WebHID as an intended client, and
the vendor usage page exists precisely so a configurator can open the interface
without being a driver. `Transport` in the app is an interface, so a native
build later reuses the UI unchanged.

Two things came before the UI and matter more than it:

- **The repo restructure**, which this step called for "at or before" — done
  first, as one mechanical `git mv`. Moving the firmware invalidates the
  generated CMake trees inside `.deps/` (absolute paths in their caches); delete
  `.deps/*-build` and `*-subbuild` and the ~330 MB clone survives.
- **`protocol/`**, killing the hand-copied constants. The mirror in
  `detent_proto.py` was only partly self-checking: HELLO reports four scalars,
  and nothing on the wire reports a *field offset*, so a rearrangement inside
  `detent_config_t` that preserved `sizeof` would have passed the handshake and
  then written 3288 bytes into the wrong places. A host C program now prints all
  of it from the headers, `check.sh` fails on drift, and the Python client was
  ported onto it first to prove the mechanism before a second client depended on
  it.

The other decision worth recording is **not applying on every keystroke**. There
is no partial-write verb, so one cell costs a full read, write and apply; and
every APPLY runs `config_changed()`, which by design drops every latched
binding, stops the macro player and releases sounding notes. So the app holds a
local working copy and writes on demand, and uses `READ_BEGIN`'s single-frame
CRC to notice when the console has edited the board underneath it.

Not yet run against hardware — see `tasks.md`. The mock proves the client and
the contract agree with each other, which is not the same as agreeing with the
board.

One thing this step shipped without and has since gained: **a way to edit a
profile the board is not running.** Reading was `config_active()` only, so the
app showed slot metadata and nothing else. `SLOT_READ_BEGIN` and `SLOT_WRITE`
were appended — no `PROTO_VERSION` bump, no config change — and the app grew an
edit target. `plan.md` has the decisions.
