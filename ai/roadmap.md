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

### 5. Persistence

Write the config struct to the spare ~3.9 MB of flash: versioned header + CRC,
fall back to compiled defaults on mismatch. RP2040 gotchas live here — flash
writes must run from RAM with XIP quiesced; the no-interrupts main-loop design
makes this easier. Console gets `save` / `load` / `dump` commands.

**Done when:** a config change survives power-cycle.

### 6. Config protocol

Get/set config over the wire. Vendor HID reports on the existing HID interface
is the default choice (WebHID/hidapi-friendly, driverless on Windows). Four
verbs: read config, write config, apply, save. Tested with a throwaway
Python/hidapi script, not the real app — that script stays as the protocol test
harness forever.

**Done when:** a key can be reconfigured from the host without reflashing.

### 7. Desktop app

Windows first, macOS later. Pure UI over the proven protocol — framework choice
(Tauri/Qt/.NET/...) deferred until here because steps 3-6 fix all the
semantics. Lives in this repo: the app and firmware are two ends of one wire,
and a protocol change should be one atomic commit. Restructure to `firmware/` +
`app/` + `protocol/` at or before this step — cheapest before two trees are
active. (Split into a separate repo only if the app ever targets devices that
are not this one.)

**Done when:** a key's action can be changed from a GUI and saved to the board.
