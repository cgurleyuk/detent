/**
 * Names for HID usages: `0x04` is "A", `0xe9` is "Volume up".
 *
 * Display only. The wire value is still the number, `formatAction` still emits
 * exactly what the console prints, and nothing here can change what gets
 * written to a cell -- a name that turned out to be wrong would mislabel a
 * key, never mis-bind one.
 *
 * Not generated from the firmware, unlike everything in `protocol/`: the
 * firmware does not know these names and never needs to. They come from the
 * USB HID Usage Tables (keyboard page 0x07, consumer page 0x0C), which is a
 * published spec rather than something this project defines. The firmware
 * decides which usages are *legal* -- `validate.ts` mirrors that -- and this
 * file only decides what to call them.
 *
 * One table drives both directions. `code` is the browser's
 * `KeyboardEvent.code`, which is a physical-position name and so maps to a HID
 * usage regardless of the host's keyboard layout -- that is what makes the
 * capture button honest. Entries with no `code` are usages a browser cannot
 * produce; they stay pickable from the list.
 */

/** A named usage on the keyboard page. */
export interface KeyDef {
  usage: number;
  label: string;
  /** `KeyboardEvent.code`, where the browser has one for this usage. */
  code?: string;
}

export interface KeyGroup {
  label: string;
  keys: KeyDef[];
}

/* --- The keyboard page (0x07) ---------------------------------------------- */

/*
 * Labels are lower case throughout, deliberately: they sit in a grid of
 * sixteen tiles, and lower case is what the firmware's own console help calls
 * these ("0x04 is 'a'"). Only `code` is cased, because the browser defines it.
 */
const letters: KeyDef[] = Array.from({ length: 26 }, (_, i) => ({
  usage: 0x04 + i,
  label: String.fromCharCode(97 + i),
  code: `Key${String.fromCharCode(65 + i)}`,
}));

// 1-9 run 0x1e-0x26 and zero comes *after* them at 0x27, not before.
const digits: KeyDef[] = [
  ...Array.from({ length: 9 }, (_, i) => ({
    usage: 0x1e + i,
    label: String(i + 1),
    code: `Digit${i + 1}`,
  })),
  { usage: 0x27, label: "0", code: "Digit0" },
];

const keypad: KeyDef[] = [
  { usage: 0x53, label: "num lock", code: "NumLock" },
  { usage: 0x54, label: "keypad /", code: "NumpadDivide" },
  { usage: 0x55, label: "keypad *", code: "NumpadMultiply" },
  { usage: 0x56, label: "keypad -", code: "NumpadSubtract" },
  { usage: 0x57, label: "keypad +", code: "NumpadAdd" },
  { usage: 0x58, label: "keypad enter", code: "NumpadEnter" },
  ...Array.from({ length: 9 }, (_, i) => ({
    usage: 0x59 + i,
    label: `keypad ${i + 1}`,
    code: `Numpad${i + 1}`,
  })),
  { usage: 0x62, label: "keypad 0", code: "Numpad0" },
  { usage: 0x63, label: "keypad .", code: "NumpadDecimal" },
  { usage: 0x67, label: "keypad =", code: "NumpadEqual" },
  { usage: 0x85, label: "keypad ,", code: "NumpadComma" },
];

export const KEY_GROUPS: KeyGroup[] = [
  { label: "Letters", keys: letters },
  { label: "Digits", keys: digits },
  {
    label: "Typing",
    keys: [
      { usage: 0x28, label: "enter", code: "Enter" },
      { usage: 0x2b, label: "tab", code: "Tab" },
      { usage: 0x2c, label: "space", code: "Space" },
      { usage: 0x2a, label: "backspace", code: "Backspace" },
      { usage: 0x29, label: "escape", code: "Escape" },
      { usage: 0x39, label: "caps lock", code: "CapsLock" },
    ],
  },
  {
    label: "Punctuation",
    keys: [
      { usage: 0x2d, label: "-  minus", code: "Minus" },
      { usage: 0x2e, label: "=  equals", code: "Equal" },
      { usage: 0x2f, label: "[", code: "BracketLeft" },
      { usage: 0x30, label: "]", code: "BracketRight" },
      { usage: 0x31, label: "\\  backslash", code: "Backslash" },
      { usage: 0x33, label: ";  semicolon", code: "Semicolon" },
      { usage: 0x34, label: "'  quote", code: "Quote" },
      { usage: 0x35, label: "`  backtick", code: "Backquote" },
      { usage: 0x36, label: ",  comma", code: "Comma" },
      { usage: 0x37, label: ".  period", code: "Period" },
      { usage: 0x38, label: "/  slash", code: "Slash" },
      { usage: 0x64, label: "\\  non-us", code: "IntlBackslash" },
      { usage: 0x32, label: "#  non-us" },
    ],
  },
  {
    label: "Function",
    keys: [
      ...Array.from({ length: 12 }, (_, i) => ({
        usage: 0x3a + i,
        label: `f${i + 1}`,
        code: `F${i + 1}`,
      })),
      ...Array.from({ length: 12 }, (_, i) => ({
        usage: 0x68 + i,
        label: `f${i + 13}`,
        code: `F${i + 13}`,
      })),
    ],
  },
  {
    label: "Navigation",
    keys: [
      // Short, and short in the same way as each other -- a tile is about one
      // key wide and these four sit next to one another in every list.
      { usage: 0x4f, label: "r arrow", code: "ArrowRight" },
      { usage: 0x50, label: "l arrow", code: "ArrowLeft" },
      { usage: 0x51, label: "d arrow", code: "ArrowDown" },
      { usage: 0x52, label: "u arrow", code: "ArrowUp" },
      { usage: 0x4a, label: "home", code: "Home" },
      { usage: 0x4d, label: "end", code: "End" },
      { usage: 0x4b, label: "page up", code: "PageUp" },
      { usage: 0x4e, label: "page down", code: "PageDown" },
      { usage: 0x49, label: "insert", code: "Insert" },
      { usage: 0x4c, label: "delete", code: "Delete" },
    ],
  },
  { label: "Keypad", keys: keypad },
  {
    label: "Modifiers",
    keys: [
      { usage: 0xe0, label: "left ctrl", code: "ControlLeft" },
      { usage: 0xe1, label: "left shift", code: "ShiftLeft" },
      { usage: 0xe2, label: "left alt", code: "AltLeft" },
      { usage: 0xe3, label: "left gui", code: "MetaLeft" },
      { usage: 0xe4, label: "right ctrl", code: "ControlRight" },
      { usage: 0xe5, label: "right shift", code: "ShiftRight" },
      { usage: 0xe6, label: "right alt", code: "AltRight" },
      { usage: 0xe7, label: "right gui", code: "MetaRight" },
    ],
  },
  {
    label: "System and editing",
    keys: [
      { usage: 0x46, label: "print screen", code: "PrintScreen" },
      { usage: 0x47, label: "scroll lock", code: "ScrollLock" },
      { usage: 0x48, label: "pause", code: "Pause" },
      { usage: 0x65, label: "menu", code: "ContextMenu" },
      { usage: 0x66, label: "power" },
      { usage: 0x75, label: "help", code: "Help" },
      { usage: 0x77, label: "select", code: "Select" },
      { usage: 0x79, label: "again", code: "Again" },
      { usage: 0x7a, label: "undo", code: "Undo" },
      { usage: 0x7b, label: "cut", code: "Cut" },
      { usage: 0x7c, label: "copy", code: "Copy" },
      { usage: 0x7d, label: "paste", code: "Paste" },
      { usage: 0x7e, label: "find", code: "Find" },
      { usage: 0x7f, label: "mute" },
      { usage: 0x80, label: "volume up" },
      { usage: 0x81, label: "volume down" },
    ],
  },
  {
    label: "International",
    keys: [
      { usage: 0x87, label: "ro (jis)", code: "IntlRo" },
      { usage: 0x88, label: "kana", code: "KanaMode" },
      { usage: 0x89, label: "yen", code: "IntlYen" },
      { usage: 0x8a, label: "convert", code: "Convert" },
      { usage: 0x8b, label: "non-convert", code: "NonConvert" },
      { usage: 0x90, label: "hangul", code: "Lang1" },
      { usage: 0x91, label: "hanja", code: "Lang2" },
    ],
  },
];

/* --- The consumer page (0x0C) ---------------------------------------------- */

export const CONSUMER_GROUPS: KeyGroup[] = [
  {
    label: "Playback",
    keys: [
      { usage: 0xcd, label: "play / pause" },
      { usage: 0xb0, label: "play" },
      { usage: 0xb1, label: "pause" },
      { usage: 0xb7, label: "stop" },
      { usage: 0xb5, label: "next track" },
      { usage: 0xb6, label: "previous track" },
      { usage: 0xb3, label: "fast forward" },
      { usage: 0xb4, label: "rewind" },
      { usage: 0xb2, label: "record" },
      { usage: 0xb8, label: "eject" },
    ],
  },
  {
    label: "Volume",
    keys: [
      { usage: 0xe9, label: "volume up" },
      { usage: 0xea, label: "volume down" },
      { usage: 0xe2, label: "mute" },
    ],
  },
  {
    label: "Display and power",
    keys: [
      { usage: 0x6f, label: "brightness up" },
      { usage: 0x70, label: "brightness down" },
      { usage: 0x30, label: "power" },
      { usage: 0x32, label: "sleep" },
      { usage: 0x19e, label: "lock screen" },
    ],
  },
  {
    label: "Applications",
    keys: [
      { usage: 0x183, label: "media player" },
      { usage: 0x18a, label: "mail" },
      { usage: 0x192, label: "calculator" },
      { usage: 0x194, label: "file browser" },
      { usage: 0x221, label: "search" },
      { usage: 0x223, label: "browser home" },
      { usage: 0x224, label: "browser back" },
      { usage: 0x225, label: "browser forward" },
      { usage: 0x226, label: "browser stop" },
      { usage: 0x227, label: "browser refresh" },
      { usage: 0x22a, label: "bookmarks" },
    ],
  },
];

/* --- Lookups --------------------------------------------------------------- */

function index(groups: KeyGroup[]): Map<number, string> {
  const map = new Map<number, string>();
  for (const group of groups) {
    for (const key of group.keys) map.set(key.usage, key.label);
  }
  return map;
}

const KEY_BY_USAGE = index(KEY_GROUPS);
const CONSUMER_BY_USAGE = index(CONSUMER_GROUPS);

const USAGE_BY_CODE = new Map<string, number>(
  KEY_GROUPS.flatMap((group) =>
    group.keys.filter((k) => k.code).map((k) => [k.code!, k.usage] as [string, number]),
  ),
);

/** `KeyboardEvent.code` -> HID usage, or undefined for a key with no usage. */
export function usageFromCode(code: string): number | undefined {
  return USAGE_BY_CODE.get(code);
}

/** True for the eight keys that are modifiers in their own right. A capture
 *  ignores these on the way down: Ctrl+C arrives as Ctrl, then C, and taking
 *  the first would bind the wrong one. */
export function isModifierCode(code: string): boolean {
  const usage = USAGE_BY_CODE.get(code);
  return usage !== undefined && usage >= 0xe0 && usage <= 0xe7;
}

const hex = (value: number) => `0x${value.toString(16).padStart(2, "0")}`;

/** The name of a keyboard usage, or its hex when it has none. */
export function keyName(usage: number): string {
  if (usage === 0) return "nothing";
  return KEY_BY_USAGE.get(usage) ?? hex(usage);
}

/** True when this usage is in the list, so a picker knows whether it has to
 *  offer a raw entry for the current value. */
export function isNamedKey(usage: number): boolean {
  return usage === 0 || KEY_BY_USAGE.has(usage);
}

export function consumerName(usage: number): string {
  if (usage === 0) return "nothing";
  return CONSUMER_BY_USAGE.get(usage) ?? hex(usage);
}

export function isNamedConsumer(usage: number): boolean {
  return usage === 0 || CONSUMER_BY_USAGE.has(usage);
}

/**
 * The modifier byte as a prefix: `0x03` becomes "cs+", `0x09` becomes "cg+".
 *
 * Initials rather than words, because this goes on a board tile roughly one
 * key wide -- "ctrl+shift+a" spelled out is wider than the tile and pushes the
 * key's own name off it, which loses the thing the label was for. c, s, a and
 * g are distinct in the first letter, so nothing is ambiguous.
 *
 * The high nibble is the right-hand set of the same four, so it folds onto the
 * low one -- right shift and left shift type the same character, and a tile has
 * no room to say which side it was.
 */
function modifierInitials(arg8: number): string {
  const bits = (arg8 | (arg8 >> 4)) & 0x0f;
  return ["c", "s", "a", "g"].filter((_, i) => bits & (1 << i)).join("");
}

export function modifierPrefix(arg8: number): string {
  const initials = modifierInitials(arg8);
  return initials ? `${initials}+` : "";
}

/**
 * A whole key action in one string: "cs+a".
 *
 * Modifiers with no keycode is a real binding, not a broken one -- it makes
 * the key an extra shift for as long as it is held -- so it gets "cg" rather
 * than the "cg+nothing" that falls out of gluing the two halves together.
 */
export function keyLabel(usage: number, arg8: number): string {
  if (usage === 0) return modifierInitials(arg8) || "nothing";
  return modifierPrefix(arg8) + keyName(usage);
}

/**
 * The modifier byte a keyboard event was carrying.
 *
 * Left-hand bits only. The event says a modifier was down, not which of the
 * pair, and the left-hand bit is the one every host understands.
 */
export function modsFromEvent(event: {
  ctrlKey: boolean;
  shiftKey: boolean;
  altKey: boolean;
  metaKey: boolean;
}): number {
  return (
    (event.ctrlKey ? 0x01 : 0) |
    (event.shiftKey ? 0x02 : 0) |
    (event.altKey ? 0x04 : 0) |
    (event.metaKey ? 0x08 : 0)
  );
}
