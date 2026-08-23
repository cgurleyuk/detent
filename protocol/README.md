# protocol

The wire constants, generated from the firmware headers so that no client has to
hand-copy them.

## Why

`detent_config_t` is simultaneously the runtime model, the flash image and the
protocol payload. Anything that talks to the board has to agree with it byte for
byte — where the key table starts, how wide a cell is, what `ACTION_MIDI_CC`
equals on the wire.

Before this directory existed, `scripts/detent_proto.py` carried those numbers as
a hand-maintained block, and the desktop app would have made a third copy. That
copy is only partly self-checking. `PROTO_CMD_HELLO` reports four scalars — the
protocol version, the config version, `sizeof(detent_config_t)` and the frame
size — and `hello()` compares all four, so a mismatch in *those* fails loudly at
handshake time.

No verb reports a **field offset**. Rearranging fields inside `detent_config_t`
in a way that preserved its size would sail through the handshake and then read
and write the wrong bytes, silently, which is the worst failure this protocol has
available.

So the numbers come from the compiler instead.

## How

`gen_constants.c` includes the real `firmware/src/config.h`, `storage.h`,
`proto.h` and `usb_ids.h`, and prints every constant, `sizeof` and `offsetof` as
JSON. It cannot disagree with the firmware, because it is compiled from the same
declarations the firmware is. Those four headers are kept free of SDK and TinyUSB
includes exactly so that a host compiler can read them — this is the host tool
that provision was written for.

```sh
./scripts/gen_constants.sh > protocol/constants.json   # regenerate
./scripts/gen_constants.sh | diff -u protocol/constants.json -   # what check.sh runs
```

`constants.json` is **committed** so that clients work on a machine with no C
toolchain. That makes it something that can go stale, so `scripts/check.sh`
regenerates it and fails on any difference. That check is the whole point: without
it, a committed artifact is one more copy of the constants to forget about.

Nothing in the output varies between runs — no timestamp, no path, no compiler
version — so the diff is only ever about the headers.

## Changing a layout

`CLAUDE.md` already records the rule: a layout change to `config.h` costs a
migration, and every client moves in the same commit. The mechanical part of that
is now one command.

1. Change the header, bumping `CONFIG_VERSION` if an existing field moved or
   changed meaning.
2. `./scripts/gen_constants.sh > protocol/constants.json`
3. Commit both together. `check.sh` fails if you commit only one.

## One board at a time

Most of `constants.json` is board-independent vocabulary — command numbers,
action types, frame offsets. Two groups are not.

`CONFIG_KEYS` and `ENC_COUNT` come from `firmware/src/board_pins.h` and size the
binding tables, so **a board with different geometry produces a different config
layout**: a different `sizeof(detent_config_t)`, and different offsets for
everything after the key table. The `board` group names which board the rest of
the file describes, so that is legible instead of being a silent mismatch:

```json
"board": {
  "BOARD_MODEL": 1,
  "BOARD_NAME": "detent rev A",
  "BOARD_HAS_ENC_SW": 0,
  "BOARD_MODEL_DETENT_REV_A": 1
}
```

A client should read `board_model` and `board_caps` from `PROTO_CMD_HELLO`
rather than from this file. The file says what the client was *built* against;
the handshake says what is on the end of the cable, and the board wins.
`detent_proto.py selftest` checks the two agree, because `hello()`'s four
scalars cannot: two boards can share a config version and size and still
disagree about what the bytes mean.

Capabilities are the cheap axis and geometry is the expensive one.
`BOARD_HAS_ENC_SW` costs nothing — the `enc_sw` cells exist in every config and
`PROTO_CAP_ENC_SW` says whether anything can press them. A second geometry costs
a constants file per board, plus clients that pick the right one from the
handshake instead of importing it once at the top of the module. If that day
comes, the cheaper answer is to freeze the tables at a maximum geometry and let
`board_caps` describe what is populated — one layout, one file, forever.

## What is deliberately not generated

The action and macro **grammar** — `parse_action` / `format_action`, the
vocabulary the console's `bind` and `d` share. That is control flow, not data,
and generating it across languages would cost more than the ~60 lines it saves.
It is pinned by a round-trip property test instead: `parse(format(cell)) == cell`
for every valid cell.
