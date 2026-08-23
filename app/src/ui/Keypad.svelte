<script lang="ts">
  /**
   * The board itself, drawn where the parts actually are: the 4x4 matrix with
   * both encoders above its two right-hand columns.
   *
   * It appears on the Bindings page and nowhere else: it is a picture of the
   * inputs you bind, and the other pages do not edit inputs. Within that page
   * it never moves, so a given key is always in the same place on screen.
   *
   * Tiles carry a *short* summary, never the full `bind` spec. A spec is
   * variable-length and a tile that grows to fit one stops being a picture of
   * the board; the exact text lives in the tooltip, and in the editor.
   */
  import {
    ACTION,
    CONFIG_KEYS,
    ENC_COUNT,
    MATRIX_COLS,
    MODE_CYCLE,
    SLOT_NEXT,
    SLOT_PREV,
  } from "../proto/constants";
  import { getCell, inputName, type Cell, type Table } from "../config/cells";
  import { formatAction } from "../config/grammar";
  import { consumerName, keyLabel } from "../config/keynames";
  import { session } from "../state.svelte";

  interface Props {
    /** Called when a cell is chosen. Absent means the board is inert. */
    onpick?: (table: Table, index: number) => void;
    /** The cell currently being edited, so it can be highlighted. */
    selected?: { table: Table; index: number } | null;
    /** A cell the device objected to, from an ERR_INVALID fault. */
    faulted?: { table: Table; mode: number; index: number } | null;
  }

  // $props() is how a Svelte 5 component declares its inputs. Svelte 4's
  // `export let` still parses but means something different now.
  let { onpick, selected = null, faulted = null }: Props = $props();

  const config = $derived(session.working);
  const mode = $derived(session.viewMode);

  const keys = Array.from({ length: CONFIG_KEYS }, (_, i) => i);
  const encoders = Array.from({ length: ENC_COUNT }, (_, e) => e);

  /*
   * The press row is drawn only on a board that has shaft switches. rev A is
   * populated with switchless encoders and does not route the pads, so the
   * `sw` cells are config bytes with no hardware behind them -- and a tile you
   * can bind but nobody can press is worse than no tile.
   *
   * Note the cells still exist and `cells.ts` still knows about them: the
   * bytes are part of the config format on every board, `validate.ts` walks
   * them, and `locate()` has to resolve a fault that lands there. This is the
   * affordance going away, not the data.
   */
  const encoderTables: { table: Table; glyph: string; label: string }[] = $derived(
    [
      { table: "ccw" as Table, glyph: "↺", label: "turn left" },
      { table: "sw" as Table, glyph: "●", label: "press" },
      { table: "cw" as Table, glyph: "↻", label: "turn right" },
    ].filter((t) => t.table !== "sw" || session.hasEncSw),
  );

  /** A tile's two short lines: what kind of thing it is, and what it is. */
  function summary(cell: Cell): { kind: string; detail: string; family: string } {
    switch (cell.type) {
      case ACTION.KEY:
        return { kind: "key", detail: keyLabel(cell.arg16, cell.arg8), family: "hid" };
      case ACTION.CONSUMER:
        return { kind: "media", detail: consumerName(cell.arg16), family: "hid" };
      case ACTION.MACRO:
        return { kind: "macro", detail: `#${cell.arg8}`, family: "macro" };
      case ACTION.MIDI_NOTE:
        return { kind: "note", detail: String(cell.arg16), family: "midi" };
      case ACTION.MIDI_CC:
        return { kind: "cc", detail: String(cell.arg8), family: "midi" };
      case ACTION.MODE:
        return {
          kind: "layer",
          detail: cell.arg8 === MODE_CYCLE ? "next" : String(cell.arg8),
          family: "layer",
        };
      case ACTION.SLOT:
        // The `layer` family, because switching profile and switching layer are
        // the same category of thing -- the kind line is what tells them apart.
        return {
          kind: "profile",
          detail:
            cell.arg8 === SLOT_NEXT
              ? "next"
              : cell.arg8 === SLOT_PREV
                ? "prev"
                : String(cell.arg8),
          family: "layer",
        };
      default:
        return { kind: "", detail: "—", family: "none" };
    }
  }

  function cellAt(table: Table, index: number): Cell {
    return config
      ? getCell(config, table, mode, index)
      : { type: ACTION.NONE, arg8: 0, arg16: 0 };
  }

  function isFaulted(table: Table, index: number): boolean {
    return faulted?.table === table && faulted.mode === mode && faulted.index === index;
  }

  /** The full spec, for the tooltip -- the tile itself stays short. */
  function tip(table: Table, index: number): string {
    return `${inputName(table, index)} — ${formatAction(cellAt(table, index))}`;
  }
</script>

<section class="pane">
  <header>
    <h2>The board</h2>
    <p class="hint">
      Showing <strong>mode {mode}</strong>
      {#if session.info != null && session.info.activeMode !== mode}
        · the board is running mode {session.info.activeMode}
      {:else if session.info != null}
        · the layer it is running
      {/if}
    </p>
  </header>

  {#if config}
    <div class="device" style="--cols: {MATRIX_COLS}">
      <!-- Above the two right-hand columns, which is where they sit on the PCB. -->
      <div class="encoders">
        {#each encoders as e (e)}
          <div class="encoder">
            <span class="cap">enc {e}</span>
            <div class="knob">
              {#each encoderTables as { table, glyph, label } (table)}
                {@const cell = cellAt(table, e)}
                {@const s = summary(cell)}
                <button
                  class="tile detent {s.family}"
                  class:selected={selected?.table === table && selected.index === e}
                  class:faulted={isFaulted(table, e)}
                  disabled={!onpick}
                  title="{label} — {tip(table, e)}"
                  onclick={() => onpick?.(table, e)}
                >
                  <span class="glyph">{glyph}</span>
                  <span class="detail">{s.detail}</span>
                </button>
              {/each}
            </div>
          </div>
        {/each}
      </div>

      <div class="matrix">
        {#each keys as i (i)}
          {@const cell = cellAt("key", i)}
          {@const s = summary(cell)}
          <button
            class="tile key {s.family}"
            class:selected={selected?.table === "key" && selected.index === i}
            class:faulted={isFaulted("key", i)}
            disabled={!onpick}
            title={tip("key", i)}
            onclick={() => onpick?.("key", i)}
          >
            <span class="ref mono">{inputName("key", i)}</span>
            <span class="kind">{s.kind}</span>
            <span class="detail">{s.detail}</span>
          </button>
        {/each}
      </div>
    </div>
  {/if}
</section>

<style>
  .pane {
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 16px;
  }

  h2 {
    margin: 0 0 4px;
    font-size: 15px;
  }

  .hint {
    margin: 0 0 16px;
    font-size: 12px;
    color: var(--muted);
  }

  .hint strong {
    color: var(--text);
    font-weight: 600;
  }

  .device {
    display: flex;
    flex-direction: column;
    gap: 12px;
  }

  /*
   * The encoder strip and the matrix are two grids of the same geometry --
   * same column count, same gap, same width -- so column 3 of one lands
   * exactly over column 3 of the other. Placing the encoders as items inside
   * a single grid would work too, but then the sixteen keys auto-place into
   * whatever of the top row is left over, which is not where they are.
   */
  .encoders,
  .matrix {
    display: grid;
    grid-template-columns: repeat(var(--cols), 1fr);
    gap: 8px;
  }

  .encoders > .encoder:first-child {
    grid-column: 3;
  }

  .encoder {
    display: flex;
    flex-direction: column;
    gap: 4px;
  }

  .cap {
    font-size: 10px;
    text-transform: uppercase;
    letter-spacing: 0.06em;
    color: var(--muted);
  }

  /*
   * The three things one encoder can do, stacked. Side by side they were a
   * third of a key's width each, which is not enough for a name -- and a name
   * is the whole point of the tile.
   */
  .knob {
    display: flex;
    flex-direction: column;
    gap: 2px;
    padding: 3px;
    border: 1px solid var(--line);
    border-radius: var(--radius);
    background: var(--bg);
  }

  /* Every input on the board is one of these, so they read as one family. */
  .tile {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 2px;
    padding: 6px 4px;
    background: var(--panel-raised);
    border: 1px solid var(--line);
    text-align: center;
    overflow: hidden;
  }

  .tile:disabled {
    opacity: 1;
    cursor: default;
  }

  .tile.key {
    aspect-ratio: 1;
    border-radius: 8px;
    position: relative;
  }

  .tile.detent {
    flex-direction: row;
    align-items: center;
    justify-content: flex-start;
    text-align: left;
    border-radius: 4px;
    border-color: transparent;
    background: none;
    padding: 3px 4px;
    gap: 4px;
  }

  .tile.detent:hover:not(:disabled) {
    background: var(--panel-raised);
  }

  .ref {
    position: absolute;
    top: 5px;
    left: 6px;
    font-size: 9px;
    color: var(--muted);
    letter-spacing: 0.02em;
  }

  .glyph {
    font-size: 12px;
    line-height: 1;
    flex: none;
    width: 1em;
    color: var(--muted);
  }

  .kind {
    font-size: 10px;
    text-transform: uppercase;
    letter-spacing: 0.05em;
    color: var(--muted);
  }

  /* Names are longer than the hex they replaced, so a tile gets two lines
     before it gives up and clips. The exact spec is in the tooltip. */
  .detail {
    font-size: 12px;
    line-height: 1.2;
    max-width: 100%;
    overflow: hidden;
    overflow-wrap: anywhere;
    display: -webkit-box;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    line-clamp: 2;
  }

  .tile.detent .detail {
    font-size: 10px;
    line-height: 1.15;
    color: var(--text);
  }

  /* What kind of thing a tile does, at a glance. */
  .tile.hid .kind {
    color: var(--accent);
  }
  .tile.macro .kind {
    color: var(--warn);
  }
  .tile.midi .kind {
    color: var(--ok);
  }
  .tile.layer .kind {
    color: var(--accent-alt);
  }
  .tile.none .detail {
    color: var(--muted);
  }

  .tile.selected {
    border-color: var(--accent);
    background: var(--accent-dim);
  }

  .tile.detent.selected {
    background: var(--accent-dim);
  }

  .tile.faulted {
    border-color: var(--error);
    background: color-mix(in srgb, var(--error) 22%, var(--panel-raised));
  }
</style>
