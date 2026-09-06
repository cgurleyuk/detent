/**
 * Getting a config out of the app and back in.
 *
 * The file format is **the raw config bytes**, nothing wrapped around them.
 * That is the whole design:
 *
 *   - It is already self-describing. The first eight bytes are the magic
 *     `DENT`, the version and the size, which is exactly what a restore needs
 *     to refuse a file from a different firmware.
 *   - It is byte-identical by construction. A backup and a restore cannot drift
 *     from what the device holds, because they are the same bytes.
 *   - `scripts/detent_proto.py write` already reads and writes it, with no new
 *     code on either side.
 *
 * A JSON wrapper would read better and would be worse: it breaks byte-identity,
 * and it would need a third copy of the grammar to produce. Readability is
 * served separately, by `toBindCommands` below.
 */

import { CONFIG_SIZE, ENC_COUNT, CONFIG_KEYS, MODE_COUNT } from "../proto/constants";
import {
  getSettings,
  inputName,
  getCell,
  getHeader,
  looksLikeConfig,
  macroLength,
  type Table,
} from "./cells";
import { formatAction } from "./grammar";
import { validateConfig } from "./validate";

export const BACKUP_EXTENSION = ".detent";

/**
 * A name that says which board, which profile and when, so a folder of these is
 * navigable.
 *
 * `slot` is the profile the bytes came from, omitted for the live config --
 * once a slot can be backed up without loading it, four files from one board on
 * one day are otherwise indistinguishable.
 */
export function backupFilename(boardId: string, when: Date, slot?: number): string {
  const stamp = when.toISOString().slice(0, 19).replace(/[:T]/g, "-");
  const which = slot === undefined ? "" : `-slot${slot}`;
  return `detent-${boardId.slice(0, 8)}${which}-${stamp}${BACKUP_EXTENSION}`;
}

/** Hand the config to the browser as a download. */
export function downloadConfig(config: Uint8Array, filename: string): void {
  // A fresh copy into its own buffer: `config` may be a view onto something
  // larger, and Blob would take the whole backing store.
  const blob = new Blob([config.slice()], { type: "application/octet-stream" });
  const url = URL.createObjectURL(blob);
  try {
    const link = document.createElement("a");
    link.href = url;
    link.download = filename;
    link.click();
  } finally {
    // Revoking immediately is safe: the click has already started the save.
    URL.revokeObjectURL(url);
  }
}

export class RestoreError extends Error {}

/**
 * Check a file's bytes before letting them anywhere near the board.
 *
 * Deliberately strict, and in the firmware's own order: size, then the header,
 * then the semantic pass. A file that fails here never reaches `APPLY`, so the
 * user gets a sentence rather than an `ERR_INVALID` with a byte offset.
 */
export function parseBackup(bytes: Uint8Array): Uint8Array {
  if (bytes.length !== CONFIG_SIZE) {
    throw new RestoreError(
      `This file is ${bytes.length} bytes; a detent config is exactly ${CONFIG_SIZE}. ` +
        `It is either not a config backup, or one saved before the macro step ` +
        `format grew -- an older backup cannot be restored onto this firmware.`,
    );
  }

  if (!looksLikeConfig(bytes)) {
    const header = getHeader(bytes);
    throw new RestoreError(
      `This file is the right size but not a config this app understands ` +
        `(magic 0x${header.magic.toString(16)}, version ${header.version}). ` +
        `It may be from a different firmware version.`,
    );
  }

  const fault = validateConfig(bytes);
  if (fault) {
    throw new RestoreError(
      `This config would be refused by the board: something is out of range at ` +
        `byte ${fault.offset}. The file may be damaged.`,
    );
  }

  return bytes.slice();
}

export async function readBackupFile(file: File): Promise<Uint8Array> {
  return parseBackup(new Uint8Array(await file.arrayBuffer()));
}

/* --- Human-readable export -------------------------------------------------- */

const ENCODER_TABLES: readonly Table[] = ["cw", "ccw", "sw"];

/**
 * The config as console commands, for pasting into a terminal or into
 * `detent_proto.py`.
 *
 * Free to produce, because `formatAction` already emits exactly the spec that
 * `bind` parses -- that round trip is a property the project maintains
 * deliberately, and this is what it buys.
 *
 * **Bindings and settings only.** The console has no command that edits a
 * macro, so macros cannot be expressed this way and are reported as a comment
 * rather than silently dropped. The `.detent` file is the complete backup; this
 * is for reading, sharing and diffing.
 */
export function toBindCommands(config: Uint8Array): string {
  const lines: string[] = [];
  const settings = getSettings(config);

  lines.push("# detent config as console commands");
  lines.push("# Bindings and settings only -- the console cannot edit macros.");
  lines.push("");

  lines.push(`set mode ${settings.defaultMode}`);
  lines.push(`set ch ${settings.midiChannel}`);
  lines.push(`set vel ${settings.midiVelocity}`);
  lines.push(`set ccrel ${settings.midiCcRelative}`);
  lines.push("");

  for (let mode = 0; mode < MODE_COUNT; mode++) {
    lines.push(`# mode ${mode}`);
    for (let i = 0; i < CONFIG_KEYS; i++) {
      lines.push(bindLine(config, mode, "key", i));
    }
    for (let e = 0; e < ENC_COUNT; e++) {
      for (const table of ENCODER_TABLES) {
        lines.push(bindLine(config, mode, table, e));
      }
    }
    lines.push("");
  }

  const used: string[] = [];
  for (let slot = 0; slot < 16; slot++) {
    const length = macroLength(config, slot);
    if (length) used.push(`${slot} (${length} steps)`);
  }
  if (used.length) {
    lines.push(`# macros in use, not reproducible here: ${used.join(", ")}`);
    lines.push(`# use a ${BACKUP_EXTENSION} file to carry those.`);
  }

  return lines.join("\n");
}

function bindLine(config: Uint8Array, mode: number, table: Table, index: number): string {
  // formatAction pads its output to line up in a dump. As a command the padding
  // is only noise -- the console splits on whitespace either way -- so collapse
  // it.
  const spec = formatAction(getCell(config, table, mode, index)).replace(/\s+/g, " ");
  return `bind ${mode} ${inputName(table, index)} ${spec}`;
}
