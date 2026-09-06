# app

The desktop configurator for `detent`, as a static web app over WebHID.

## Why a web app

One artifact covers Windows, macOS and Linux with no installer, no code signing
and no notarization. The cost is that it runs in Chromium browsers only — Chrome,
Edge, Brave. Firefox and Safari do not implement WebHID and there is no
workaround. VIA, Oryx and Wootility all made the same trade.

The firmware was built expecting this. `firmware/src/proto.h` explains why the
config protocol got its own HID interface with a vendor usage page: Windows and
macOS both refuse user-mode access to keyboard collections, and a vendor page is
the one thing no OS claims. That decision is what makes a driverless,
administrator-free configurator possible at all.

## Running it

```sh
npm install
npm run dev       # http://localhost:5173
npm test          # the whole suite, no hardware needed
npm run typecheck # includes the .svelte files, via svelte-check
npm run build     # a static bundle in dist/
```

No board to hand? The app has a **simulated board** built in — the same one the
tests run against, refusals included. Click "Try a simulated board". Everything
except actually typing a character works.

`scripts/check.sh` at the repo root runs both of those too, and skips them
cleanly if `node_modules` is missing — the firmware must stay buildable on a
machine with no JavaScript toolchain.

WebHID needs a **secure context**: `https://` or `localhost`. `file://` is not
one, so opening a built page straight off disk gives `navigator.hid === undefined`.
On Linux, Chrome opens `/dev/hidrawN` like anything else, so it needs the same
udev rule `scripts/detent_proto.py` documents in its docstring.

## Svelte 5 in five minutes

**Read this before searching the web.** Svelte 5 replaced its reactivity system
with "runes", and most Svelte material online is written for Svelte 4, where the
syntax was different and no longer works. An answer that looks reasonable may
simply be for the old version. This section covers everything this app uses, so
the reference is here rather than in a search result.

The mental model: **a variable declared with `$state` updates the screen when you
assign to it.** That is the whole idea. No setter to call, no dependency array.

```svelte
<script lang="ts">
  let count = $state(0);              // reactive: assigning re-renders
  let doubled = $derived(count * 2);  // recomputed when count changes

  // $derived.by is the same thing when it needs more than one expression.
  let parity = $derived.by(() => (count % 2 === 0 ? "even" : "odd"));
</script>

<button onclick={() => count++}>{count} is {parity}, doubled is {doubled}</button>
```

The five runes this codebase uses, and nothing else:

| Rune | What it is for | Svelte 4 equivalent, for when you find old answers |
|---|---|---|
| `$state(v)` | A value the UI follows | a plain `let` |
| `$state.raw(v)` | Same, but only reassignment counts — see below | — |
| `$derived(expr)` | A value computed from other state | `$: doubled = count * 2` |
| `$derived.by(fn)` | `$derived` with a function body | `$:` block |
| `$props()` | A component's inputs | `export let foo` |

Two more things that changed, and that old examples get wrong:

- **Events are plain attributes.** `onclick={handler}`, not `on:click={handler}`.
- **Mounting uses `mount()`.** `new App({ target })` was Svelte 4 and is gone.
  See `src/main.ts`.

**Why `$state.raw` for the config.** Plain `$state` deep-proxies an object so
that mutating a property triggers an update. That is the wrong model for a
3288-byte payload held as raw bytes: patching a byte in place would not notify
anything, and proxying every byte would be waste. So the two config buffers are
`$state.raw`, and every edit copies, patches the copy and reassigns — the
reassignment is what the UI reacts to. See `editCell` in `src/state.svelte.ts`.
A 3288-byte copy costs microseconds, and in exchange `deviceCopy` can never be
quietly mutated into agreeing with `working`, which is the bug that would break
drift detection.

**Runes outside a component** need a `.svelte.ts` (or `.svelte.js`) file
extension — that is what tells the compiler to process it. Hence
`state.svelte.ts`.

## Layout

```
src/proto/      the wire: frames, CRC, transport, client, and a mock device
src/config/     the payload: cell access, the bind grammar, validation
src/ui/         components
src/state.svelte.ts   the session: connection, edit target, working copy, dirty
```

**`proto/transport.ts` is the seam.** Frames in, frames out, and nothing above it
knows what a browser is. Two things follow, and both are why it exists:

- `proto/mock.ts` implements it in pure TypeScript — the shared staging buffer,
  all four `proto_state` values, every refusal `proto.c` can produce, in the
  order it produces them. The whole app is developable and testable with no
  board attached.
- If this ever needs to be a native app, only that interface gets a new
  implementation. Not one line of UI moves.

**Constants are never hand-copied.** `proto/constants.ts` imports
`protocol/constants.json`, which is generated from the firmware headers by a C
program that reads them with `sizeof` and `offsetof`. See `protocol/README.md`
for why: a hand-copied field offset was the one mistake nothing on the wire could
catch.

**The config is bytes.** It is held as the 3288 bytes the device sent and patched
in place, never parsed into an object and rebuilt, because a round trip has to be
byte-identical and the surest way to keep it that way is to never rebuild the
struct.

## The editing model

A local working copy, with an explicit write. Not auto-apply.

Every `APPLY` runs the firmware's `config_changed()`, which by design drops every
latched binding, stops the macro player and releases sounding notes — so applying
on each keystroke would be user-visible, quite apart from costing a full 3288-byte
read and write per cell. Explicit apply also matches the firmware's own
atomic-commit design: nothing touches the live config before the `APPLY` verb, so
every way a transfer can end badly costs nothing.

Because the CDC console can edit the config behind this app's back,
`PROTO_CMD_READ_BEGIN` returns a CRC-32 of the live config in a single frame.
That is the drift check: compare it before writing, and offer to re-read rather
than silently overwriting someone's console edit.

### What is being edited

`session.target` is either the live config or one of the four flash profiles,
and it picks the verbs at both ends: `READ_BEGIN`/`APPLY` for live,
`SLOT_READ_BEGIN`/`SLOT_WRITE` for a slot. A slot is read and written without
loading it, so the board goes on running whatever it was running — that is the
whole feature, and it is what "editing" means in the write bar's selector and in
the Slots page's per-row **Edit**.

Everything above that seam is target-agnostic. `working` is just bytes, so
Bindings, Macros and Backup have no idea which config they are showing. Three
things are worth knowing before changing any of it:

- `dirty` means *the target does not hold what is on screen*, not *you typed
  something*. An empty slot holds nothing, so it is dirty the moment it is
  targeted — which is what lets one button create it from a seed.
- That seed is **blank** — every binding `ACTION_NONE`, every macro slot empty,
  and the settings block at the firmware's values so the first note bound is not
  silent at velocity 0. Not a copy of the live config, which makes a "new"
  profile that is quietly a duplicate; and not the compiled defaults, which this
  app has no copy of and could only get by reloading the live config.
- The board can change profiles on its own (a key bound to `ACTION_SLOT`). The
  1 Hz `STATUS` poll catches it, and what happens next depends on the target: on
  live with nothing to lose, the app just follows; on live with unsaved edits,
  the drift banner; on a slot, nothing at all, because the bytes being edited
  did not move.

Writing a slot that happens to be the running one leaves flash and RAM
disagreeing on purpose. The app says so and offers a `LOAD`; it never does it
for you, because that runs `config_changed()`.

## Testing

`npm test` covers the frame codec, the CRC against published check vectors, the
cell accessors and their inverse, the `bind` grammar's round trip over every
valid cell, the validation mirror against known-bad fixtures, and a contract test
running the client against the mock through the same assertions
`detent_proto.py selftest` makes against real firmware.

One limit worth knowing: the mock and the client share `crc32.ts` and
`validate.ts`, so the contract test cannot catch either of those diverging from
the firmware — they would be wrong identically on both sides. What covers them is
`crc32.test.ts`, pinned to published vectors, and `validate.test.ts`, whose fault
codes and offsets are transcribed from `firmware/src/config.c` by hand. Past
that, it takes hardware and `detent_proto.py selftest`.
