<script lang="ts">
  /**
   * The board, as it is bound in one layer: the 4x4 matrix and both encoders.
   *
   * Read-only for now. The binding editor arrives next and hangs off `onpick`.
   */
  import { CONFIG_KEYS, ENC_COUNT, MATRIX_COLS, MODE_COUNT } from "../proto/constants";
  import { getCell, inputName, type Table } from "../config/cells";
  import { formatAction } from "../config/grammar";
  import { session } from "../state.svelte";

  interface Props {
    /** Called when a cell is chosen. Absent means the grid is inert. */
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

  /** Every layer the config has, for the mode tabs. */
  const modes = Array.from({ length: MODE_COUNT }, (_, m) => m);
  const encoders = Array.from({ length: ENC_COUNT }, (_, e) => e);
  const encoderTables: { table: Table; label: string }[] = [
    { table: "cw", label: "turn right" },
    { table: "ccw", label: "turn left" },
    { table: "sw", label: "press" },
  ];

  function spec(table: Table, index: number): string {
    return config ? formatAction(getCell(config, table, mode, index)) : "";
  }

  function isFaulted(table: Table, index: number): boolean {
    return faulted?.table === table && faulted.mode === mode && faulted.index === index;
  }
</script>

{#if config}
  <section>
    <nav class="modes">
      {#each modes as m (m)}
        <button
          class:active={mode === m}
          onclick={() => (session.viewMode = m)}
          title={m === 0 ? "the HID layer" : "the MIDI layer"}
        >
          mode {m}
          {#if session.info?.activeMode === m}
            <span class="live" title="the layer the board is in right now">●</span>
          {/if}
        </button>
      {/each}
      <span class="hint">
        Showing what each input does in this layer. The board is in mode
        {session.info?.activeMode ?? "?"}.
      </span>
    </nav>

    <div class="grid" style="--cols: {MATRIX_COLS}">
      {#each Array.from({ length: CONFIG_KEYS }, (_, i) => i) as i (i)}
        <button
          class="cell key"
          class:selected={selected?.table === "key" && selected.index === i}
          class:faulted={isFaulted("key", i)}
          class:inert={!onpick}
          disabled={!onpick}
          onclick={() => onpick?.("key", i)}
        >
          <span class="name">{inputName("key", i)}</span>
          <span class="spec mono">{spec("key", i)}</span>
        </button>
      {/each}
    </div>

    <div class="encoders">
      {#each encoders as e (e)}
        <div class="encoder">
          <h3>encoder {e}</h3>
          {#each encoderTables as { table, label } (table)}
            <button
              class="cell enc"
              class:selected={selected?.table === table && selected.index === e}
              class:faulted={isFaulted(table, e)}
              class:inert={!onpick}
              disabled={!onpick}
              onclick={() => onpick?.(table, e)}
            >
              <span class="name">{label}</span>
              <span class="spec mono">{spec(table, e)}</span>
            </button>
          {/each}
        </div>
      {/each}
    </div>
  </section>
{/if}

<style>
  section {
    padding: 16px;
  }

  .modes {
    display: flex;
    align-items: center;
    gap: 8px;
    margin-bottom: 16px;
  }

  .modes button.active {
    background: var(--accent-dim);
    border-color: var(--accent);
  }

  .live {
    color: var(--ok);
    font-size: 10px;
    vertical-align: middle;
  }

  .hint {
    color: var(--muted);
    font-size: 12px;
    margin-left: 8px;
  }

  .grid {
    display: grid;
    grid-template-columns: repeat(var(--cols), minmax(120px, 1fr));
    gap: 8px;
    max-width: 720px;
  }

  .encoders {
    display: flex;
    gap: 24px;
    margin-top: 24px;
  }

  .encoder h3 {
    margin: 0 0 8px;
    font-size: 12px;
    font-weight: 600;
    color: var(--muted);
    text-transform: uppercase;
    letter-spacing: 0.05em;
  }

  .encoder {
    display: flex;
    flex-direction: column;
    gap: 8px;
    min-width: 200px;
  }

  .cell {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: 4px;
    padding: 10px;
    background: var(--panel);
    text-align: left;
  }

  .cell.key {
    aspect-ratio: 1.4;
    justify-content: center;
  }

  .cell.inert {
    opacity: 1;
    cursor: default;
  }

  .cell.selected {
    border-color: var(--accent);
    background: var(--panel-raised);
  }

  .cell.faulted {
    border-color: var(--error);
    background: color-mix(in srgb, var(--error) 18%, var(--panel));
  }

  .name {
    font-size: 11px;
    color: var(--muted);
    text-transform: uppercase;
    letter-spacing: 0.04em;
  }

  .spec {
    font-size: 12px;
    white-space: pre;
  }
</style>
