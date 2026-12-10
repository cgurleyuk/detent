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

  /*
   * The caps settle onto the board once per connection, staggered, and then
   * never again in sequence: this component is unmounted by every tab switch,
   * and replaying the moment the board arrived on each glance back at
   * Bindings would turn a signal into noise. After that, a cap still drops
   * into place on its own when a footprint gets a binding -- that one answers
   * an edit, so it stays.
   */
  let seating = $state(!seated);
  seated = true;
  $effect(() => {
    if (!seating) return;
    const timer = setTimeout(() => (seating = false), 900);
    return () => clearTimeout(timer);
  });
</script>

<script module lang="ts">
  /** Whether this connection's board has been drawn yet. Module scope, so it
   *  outlives the component; App clears it when the board goes away. */
  let seated = false;

  export function forgetSeating(): void {
    seated = false;
  }
</script>

<section class="pane">
  <header>
    <!-- The board's own name, as it reports it. A firmware too old to send
         one gets the generic word instead. -->
    <h2>{session.info?.boardName || "The board"}</h2>
    <p class="hint">
      {#if session.info != null && session.info.activeMode !== mode}
        Showing layer {mode}. The board is running layer {session.info.activeMode}.
      {:else if session.info != null}
        Showing layer {mode}, the one the board is running.
      {:else}
        Showing layer {mode}.
      {/if}
    </p>
  </header>

  {#if config}
    <div class="device" class:seating style="--cols: {MATRIX_COLS}">
      <!-- Above the two right-hand columns, which is where they sit on the PCB. -->
      <div class="encoders">
        {#each encoders as e (e)}
          <div class="encoder">
            <span class="cap mono">e{e}</span>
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
          <!-- A bound key wears a cap; an unbound one is a bare footprint.
               "Nothing here" should look like nothing is there. -->
          <button
            class="tile key {s.family}"
            class:capped={s.family !== "none"}
            class:selected={selected?.table === "key" && selected.index === i}
            class:faulted={isFaulted("key", i)}
            style="--i: {i}"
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
  /*
   * The board's frame: a dark display with cyan corner brackets, the way an
   * instrument marks the edge of what it is showing. The brackets are
   * background gradients rather than elements: nothing should be able to
   * focus or click them.
   */
  .pane {
    --b: 14px;
    --t: 2px;
    --c: var(--signal);
    background:
      linear-gradient(var(--c) 0 0) left top / var(--b) var(--t) no-repeat,
      linear-gradient(var(--c) 0 0) left top / var(--t) var(--b) no-repeat,
      linear-gradient(var(--c) 0 0) right top / var(--b) var(--t) no-repeat,
      linear-gradient(var(--c) 0 0) right top / var(--t) var(--b) no-repeat,
      linear-gradient(var(--c) 0 0) left bottom / var(--b) var(--t) no-repeat,
      linear-gradient(var(--c) 0 0) left bottom / var(--t) var(--b) no-repeat,
      linear-gradient(var(--c) 0 0) right bottom / var(--b) var(--t) no-repeat,
      linear-gradient(var(--c) 0 0) right bottom / var(--t) var(--b) no-repeat,
      var(--panel);
    border: 1px solid var(--line);
    padding: 20px 22px 24px;
  }

  header {
    padding-left: 2px;
  }

  h2 {
    margin: 0 0 2px;
    font-size: 16px;
    font-weight: 700;
  }

  .hint {
    margin: 0 0 18px;
    font-size: 12px;
    color: var(--muted);
  }

  .device {
    display: flex;
    flex-direction: column;
    gap: 14px;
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
    gap: 10px;
  }

  .encoders > .encoder:first-child {
    grid-column: 3;
  }

  .encoder {
    display: flex;
    flex-direction: column;
    gap: 4px;
  }

  /* The encoder's console name, so it is set in mono like the key names. */
  .cap {
    font-size: 10px;
    color: var(--muted);
    padding-left: 2px;
  }

  /*
   * The three things one encoder can do, stacked. Side by side they were a
   * third of a key's width each, which is not enough for a name -- and a name
   * is the whole point of the tile. The well is a darker cut, where the
   * knob's body would sit.
   */
  .knob {
    display: flex;
    flex-direction: column;
    gap: 2px;
    padding: 3px;
    border-radius: 9px;
    background: var(--well);
    border: 1px solid var(--line);
  }

  /* Every input on the board is one of these, so they read as one family. */
  .tile {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 1px;
    padding: 6px 4px;
    color: inherit;
    text-align: center;
    overflow: hidden;
  }

  .tile:disabled {
    opacity: 1;
    cursor: default;
  }

  /* A bare footprint: an outline where a switch nobody bound would be. */
  .tile.key {
    aspect-ratio: 1;
    position: relative;
    border-radius: var(--radius-cap);
    background: transparent;
    border: 1.5px dashed var(--line-strong);
  }

  .tile.key:hover:not(:disabled) {
    border-color: var(--muted);
  }

  /* A cap: a raised block, lit faintly along the top edge and shadowed along
     the bottom, so it reads as standing on the board rather than drawn on it. */
  .tile.key.capped {
    background: linear-gradient(180deg, #2a2556, var(--cap));
    border: 1px solid var(--cap-edge);
    box-shadow:
      inset 0 1px 0 rgb(255 255 255 / 0.07),
      inset 0 -3px 0 rgb(0 0 0 / 0.32),
      0 2px 0 rgb(0 0 0 / 0.45);
  }

  .tile.key.capped:hover:not(:disabled) {
    border-color: var(--line-strong);
  }

  .capped {
    animation: seat 280ms cubic-bezier(0.2, 0.9, 0.25, 1) both;
  }

  .seating .capped {
    animation-delay: calc(var(--i) * 26ms + 80ms);
  }

  @keyframes seat {
    from {
      opacity: 0;
      transform: translateY(-8px) scale(1.04);
      box-shadow: 0 12px 16px -6px rgb(0 0 0 / 0.6);
    }
  }

  .tile.detent {
    flex-direction: row;
    align-items: center;
    justify-content: flex-start;
    text-align: left;
    border-radius: 6px;
    border: 1px solid transparent;
    background: none;
    padding: 3px 6px;
    gap: 6px;
  }

  .tile.detent:hover:not(:disabled) {
    background: var(--panel-raised);
    border-color: var(--line);
  }

  .ref {
    position: absolute;
    top: 4px;
    left: 6px;
    font-size: 9px;
    color: var(--muted);
  }

  .glyph {
    font-size: 12px;
    line-height: 1;
    flex: none;
    width: 1em;
    color: var(--signal);
  }

  /* The legend is what a cap is read for, so it is the big line; the kind
     above it is the small coloured note of what family it belongs to. */
  .kind {
    font-size: 10px;
  }

  /* Names are longer than the hex they replaced, so a tile gets two lines
     before it gives up and clips. The exact spec is in the tooltip. */
  .detail {
    font-size: 14px;
    font-weight: 700;
    line-height: 1.15;
    max-width: 100%;
    overflow: hidden;
    overflow-wrap: anywhere;
    display: -webkit-box;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    line-clamp: 2;
  }

  /* Break inside a word only when the word cannot fit a line of its own:
     "volume down" is two lines, not "volu / me down". */
  .tile.detent .detail {
    font-size: 11px;
    font-weight: 400;
    line-height: 1.15;
    overflow-wrap: break-word;
  }

  .tile.none .detail {
    font-weight: 400;
    color: var(--muted);
  }

  /* What kind of thing a tile does, at a glance. */
  .tile.hid .kind {
    color: var(--hid);
  }
  .tile.macro .kind {
    color: var(--macro);
  }
  .tile.midi .kind {
    color: var(--midi);
  }
  .tile.layer .kind {
    color: var(--layer);
  }

  /* Picked: magenta, and the only thing on the board that glows. */
  .tile.key.selected {
    border: 1.5px solid var(--pick);
    box-shadow: 0 0 0 1px var(--pick), 0 0 20px -2px color-mix(in srgb, var(--pick) 70%, transparent);
  }

  .tile.key.capped.selected {
    box-shadow:
      inset 0 -3px 0 rgb(0 0 0 / 0.32),
      0 0 0 1px var(--pick),
      0 0 20px -2px color-mix(in srgb, var(--pick) 70%, transparent);
  }

  .tile.detent.selected {
    background: var(--pick);
    color: var(--pick-ink);
  }

  .tile.detent.selected .glyph,
  .tile.detent.selected.none .detail {
    color: var(--pick-ink);
  }

  .tile.faulted,
  .tile.key.faulted {
    border: 1.5px solid var(--error);
    background: color-mix(in srgb, var(--error) 22%, var(--cap));
  }

  /* A phone: the board keeps its geometry, it just gives up some margin. */
  @media (max-width: 480px) {
    .pane {
      padding: 18px 12px 20px;
    }

    .encoders,
    .matrix {
      gap: 7px;
    }

    .tile.detent {
      padding: 3px 4px;
      gap: 3px;
    }

    .tile.detent .detail {
      font-size: 10px;
    }
  }
</style>
