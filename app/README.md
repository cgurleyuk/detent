# app

The `detent` configurator: a static web app that talks to the board over
WebHID. It runs on Windows, macOS and Linux with nothing to install, but only
in Chromium browsers (Chrome, Edge, Brave). Firefox and Safari don't support
WebHID.

## Running it

```sh
npm install
npm run dev        # http://localhost:5173
npm test           # the whole suite, no hardware needed
npm run typecheck  # includes the .svelte files, via svelte-check
npm run build      # static bundle in dist/
```

**No board?** Click *Try a simulated board*. It's the same mock device the
tests use, so everything works except actually typing.

- **Serve the build, don't open it from disk.** WebHID only works over
  `https://` or on `localhost`, so a page opened from disk (`file://`) can't
  see the board.
- **Linux needs the udev rule** from the root README, because Chrome opens
  `/dev/hidrawN` like any other program.
- **The firmware never needs Node.** `scripts/check.sh` runs `npm test` and
  `npm run typecheck`, and skips them if `node_modules` is missing.

## Layout

```
src/proto/           the wire: frames, CRC, transport, client, mock device
src/config/          the payload: cell access, bind grammar, validation, backup
src/ui/              Svelte components
src/state.svelte.ts  the session: connection, edit target, working copy, dirty
```

- **`proto/transport.ts` is the seam.** Frames go in and out, and nothing above
  it knows about the browser. `proto/mock.ts` implements it in pure TypeScript,
  with every refusal in the order the firmware produces it. A native app would
  only need a new implementation of that one interface.
- **Constants come from `protocol/constants.json`**, which is generated from
  the firmware headers. They are never copied by hand.
- **The config stays bytes.** The app keeps the 3288 bytes the device sent and
  patches them in place. It never parses them into an object and rebuilds
  them, so a round trip is always byte-identical.
- **Edits are local until you write.** Every `APPLY` releases held keys, stops
  the macro player and silences sounding notes, so the app never applies
  automatically. Before each write it compares a CRC of the board's config
  with the one it read, and refuses if the console changed something in
  between.
- **The target is the live config or one of the four slots.** Writing a slot
  doesn't load it, so the board keeps playing what it was playing. An empty
  slot starts blank, not as a copy of the running config.

## Svelte 5 in five minutes

Svelte 5 replaced its reactivity system with "runes", and most Svelte material
online is still for Svelte 4, whose syntax no longer works. This section covers
everything this app uses.

The idea: **a variable declared with `$state` updates the screen when you
assign to it.** There's no setter to call and no dependency list.

```svelte
<script lang="ts">
  let count = $state(0);              // reactive: assigning re-renders
  let doubled = $derived(count * 2);  // recomputed when count changes
  let parity = $derived.by(() => (count % 2 === 0 ? "even" : "odd"));
</script>

<button onclick={() => count++}>{count} is {parity}, doubled is {doubled}</button>
```

| Rune | Use | Svelte 4 equivalent |
|---|---|---|
| `$state(v)` | a value the UI follows | plain `let` |
| `$state.raw(v)` | same, but only reassignment triggers updates | — |
| `$derived(expr)` | a value computed from other state | `$: x = ...` |
| `$derived.by(fn)` | `$derived` with a function body | `$:` block |
| `$props()` | a component's inputs | `export let foo` |

- **Events are plain attributes:** `onclick={...}`, not `on:click={...}`.
- **Mounting uses `mount()`**, not `new App({ target })`. See `src/main.ts`.
- **Runes outside a component** need a `.svelte.ts` file name, hence
  `state.svelte.ts`.
- **The config buffers use `$state.raw`.** Plain `$state` would wrap every byte
  so it can track changes, and editing a byte in place still wouldn't trigger
  an update. So each edit copies the buffer, patches the copy and reassigns
  it, and the reassignment is what updates the UI. See `editCell` in
  `src/state.svelte.ts`.

## Testing

`npm test` covers the frame codec, the CRC, the cell accessors, the `bind`
grammar round trip, validation, and a contract test that runs the client
against the mock.

One blind spot: the client and the mock share `crc32.ts` and `validate.ts`, so
a bug in either would be wrong on both sides and the contract test would still
pass. Those two are instead pinned to published CRC vectors and to fault
offsets copied from `firmware/src/config.c`. Anything beyond that needs the
board and `detent_proto.py selftest`.
