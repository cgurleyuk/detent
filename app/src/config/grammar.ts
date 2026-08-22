/**
 * The `bind` vocabulary: a spec string to a cell, and back.
 *
 * A third implementation of the same grammar, after `console.c`'s
 * `parse_action` / `print_action` and `detent_proto.py`'s. Deliberately not
 * generated -- it is control flow, not data, and generating it across three
 * languages would cost more than the sixty lines it saves. What pins it instead
 * is a property: `parseAction(formatAction(cell))` returns the same cell, for
 * every cell that is valid, checked in `grammar.test.ts`.
 *
 * The output has to stay character-identical to what the console's `d` prints,
 * because that round trip is a documented property of the project: a dump
 * should be re-typable, and a spec pasted from the console, the Python client
 * or this app must work in all three.
 */

import {
  ACTION,
  MACRO_SLOTS,
  MODE_COUNT,
  MODE_CYCLE,
  SLOT_NEXT,
  SLOT_PREV,
  STORAGE_SLOTS,
} from "../proto/constants";
import type { Cell } from "./cells";

export class GrammarError extends Error {}

/**
 * Decimal, or hex with an explicit `0x` -- never octal, never bare hex.
 *
 * The reason is in the README: `10` cannot be allowed to mean both ten and
 * sixteen. Bare `1e` is refused rather than guessed at.
 */
export function parseNumber(token: string, limit: number): number {
  const text = token.toLowerCase();
  let value: number;

  if (text.startsWith("0x")) {
    const digits = text.slice(2);
    if (!/^[0-9a-f]+$/.test(digits)) {
      throw new GrammarError(`'${token}' is not a hex number`);
    }
    value = parseInt(digits, 16);
  } else if (/^[0-9]+$/.test(text)) {
    value = parseInt(text, 10);
  } else {
    throw new GrammarError(`'${token}' is not a number (hex needs an explicit 0x)`);
  }

  if (value > limit) {
    throw new GrammarError(`${token} is out of range (max ${limit})`);
  }
  return value;
}

/** A `bind` spec -> a cell. Accepts the tokens after `bind <mode> <input>`. */
export function parseAction(tokens: readonly string[]): Cell {
  if (tokens.length === 0) {
    throw new GrammarError("empty spec");
  }
  const verb = tokens[0]!.toLowerCase();
  const args = tokens.slice(1);

  const arity = (form: string): never => {
    throw new GrammarError(`usage: ${form}`);
  };
  const cell = (type: number, arg8: number, arg16: number): Cell => ({ type, arg8, arg16 });

  switch (verb) {
    case "none":
      return cell(ACTION.NONE, 0, 0);

    case "key":
      if (args.length === 1) return cell(ACTION.KEY, 0, parseNumber(args[0]!, 0xff));
      if (args.length === 2) {
        return cell(ACTION.KEY, parseNumber(args[0]!, 0xff), parseNumber(args[1]!, 0xff));
      }
      return arity("key <keycode>   or   key <modifiers> <keycode>");

    case "cons":
      if (args.length !== 1) return arity("cons <usage>");
      return cell(ACTION.CONSUMER, 0, parseNumber(args[0]!, 0xffff));

    case "macro":
      if (args.length !== 1) return arity("macro <slot>");
      return cell(ACTION.MACRO, parseNumber(args[0]!, MACRO_SLOTS - 1), 0);

    case "note":
      if (args.length === 1) return cell(ACTION.MIDI_NOTE, 0, parseNumber(args[0]!, 127));
      if (args.length === 2) {
        // Note first, velocity second -- the reverse of the struct order, and
        // the console reads it the same way round.
        return cell(ACTION.MIDI_NOTE, parseNumber(args[1]!, 127), parseNumber(args[0]!, 127));
      }
      return arity("note <note>   or   note <note> <velocity>");

    case "cc":
      if (args.length !== 2) return arity("cc <cc> <value>");
      return cell(ACTION.MIDI_CC, parseNumber(args[0]!, 127), parseNumber(args[1]!, 127));

    case "mode":
      if (args.length !== 1) return arity("mode <mode>   or   mode cycle");
      if (args[0]!.toLowerCase() === "cycle") return cell(ACTION.MODE, MODE_CYCLE, 0);
      return cell(ACTION.MODE, parseNumber(args[0]!, MODE_COUNT - 1), 0);
    case "slot": {
      if (args.length !== 1) return arity("slot <slot>   or   slot next|prev");
      // Both words before the number, as `cycle` is: the sentinels are 254 and
      // 255, which parseNumber's STORAGE_SLOTS - 1 bound would reject.
      const word = args[0]!.toLowerCase();
      if (word === "next") return cell(ACTION.SLOT, SLOT_NEXT, 0);
      if (word === "prev") return cell(ACTION.SLOT, SLOT_PREV, 0);
      return cell(ACTION.SLOT, parseNumber(args[0]!, STORAGE_SLOTS - 1), 0);
    }

    default:
      throw new GrammarError(`unknown action '${verb}'`);
  }
}

/** Convenience for a whole spec string, as typed into a text field. */
export function parseActionText(spec: string): Cell {
  return parseAction(spec.trim().split(/\s+/));
}

/**
 * The exact text `print_action()` emits, padding included, so a dump from here
 * and a dump from the console are diffable line for line.
 */
export function formatAction(cell: Cell): string {
  const hex = (value: number, width: number) => `0x${value.toString(16).padStart(width, "0")}`;

  switch (cell.type) {
    case ACTION.NONE:
      return "none";
    case ACTION.KEY:
      return `key   ${hex(cell.arg8, 2)} ${hex(cell.arg16, 2)}`;
    case ACTION.CONSUMER:
      return `cons  ${hex(cell.arg16, 4)}`;
    case ACTION.MACRO:
      return `macro ${cell.arg8}`;
    case ACTION.MIDI_NOTE:
      return `note  ${cell.arg16} ${cell.arg8}`;
    case ACTION.MIDI_CC:
      return `cc    ${cell.arg8} ${cell.arg16}`;
    case ACTION.MODE:
      return cell.arg8 === MODE_CYCLE ? "mode  cycle" : `mode  ${cell.arg8}`;
    case ACTION.SLOT:
      if (cell.arg8 === SLOT_NEXT) return "slot  next";
      if (cell.arg8 === SLOT_PREV) return "slot  prev";
      return `slot  ${cell.arg8}`;
    default:
      return `type=${cell.type} (unimplemented)`;
  }
}
