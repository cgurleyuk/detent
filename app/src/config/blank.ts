/**
 * An empty profile: a valid config with nothing bound.
 *
 * What a slot that holds nothing yet starts as. The alternative was a copy of
 * whatever the board is running, which is a poor clean slate -- building a
 * MIDI-only or small macro profile then begins by deleting sixteen hex-digit
 * bindings, and a "new" profile that is silently a duplicate of the running one
 * is easy to write back without noticing.
 *
 * Not the firmware's compiled defaults either, and that is a constraint rather
 * than a preference: this app has no copy of them, and the one verb that
 * produces them (`PROTO_CMD_DEFAULTS`) reloads the live config to do it, which
 * is exactly the disturbance reading a slot without loading it exists to avoid.
 *
 * The bindings really are all zero -- `ACTION_NONE` and `MACRO_END` are both 0,
 * so the whole buffer is zeroed and only the header and the settings block are
 * written. The settings are *not* left at zero: they are the values
 * `firmware/src/config.c` compiles in, because a blank profile should be
 * playable the moment a key is bound rather than silent at velocity 0. Keep
 * them in step with that table if it ever changes -- they are duplicated here,
 * and nothing checks it, because the firmware does not put its defaults on the
 * wire.
 */

import { CONFIG_MAGIC, CONFIG_SIZE, CONFIG_VERSION, OFF } from "../proto/constants";
import { setSettings } from "./cells";

/** The settings a fresh profile gets. Mirrors `config.c`'s `defaults` block. */
export const BLANK_SETTINGS = {
  defaultMode: 0, // MODE_HID
  midiChannel: 0, // channel 1 as a DAW displays it
  midiVelocity: 100, // no pressure sensing, so one fixed velocity
  midiCcRelative: 0, // absolute: works in any DAW without setup
} as const;

/** A config with every binding unbound and every macro slot empty. */
export function blankConfig(): Uint8Array {
  const config = new Uint8Array(CONFIG_SIZE);
  const view = new DataView(config.buffer);

  view.setUint32(OFF.OFF_MAGIC, CONFIG_MAGIC, true);
  view.setUint16(OFF.OFF_VERSION, CONFIG_VERSION, true);
  view.setUint16(OFF.OFF_SIZE, CONFIG_SIZE, true);
  setSettings(config, { ...BLANK_SETTINGS });

  return config;
}
