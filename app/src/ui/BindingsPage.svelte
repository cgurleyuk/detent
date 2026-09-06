<script lang="ts">
  /**
   * The Bindings page: which layer, the board, and the input you picked.
   *
   * The board sits in the middle and stays there while you work, so an input is
   * always in the same place on screen. The layer rail is beside it because the
   * layer is what the board is showing -- the other pages have no board and no
   * use for it.
   *
   * No state of its own. `selected` lives in App, because switching tabs
   * unmounts this component and a pick should survive a glance at another page.
   */
  import BindingEditor from "./BindingEditor.svelte";
  import Keypad from "./Keypad.svelte";
  import { MODE_COUNT } from "../proto/constants";
  import type { Table } from "../config/cells";
  import { session } from "../state.svelte";

  interface Props {
    /** The input being edited, or null when nothing is picked. */
    selected: { table: Table; index: number } | null;
    /** A cell the board objected to, so the grid can mark it. */
    faulted: { table: Table; mode: number; index: number } | null;
    onpick: (table: Table, index: number) => void;
  }

  let { selected, faulted, onpick }: Props = $props();

  const modes = Array.from({ length: MODE_COUNT }, (_, m) => m);
</script>

<div class="bindings">
  <nav class="rail">
    <span class="cap">Layer</span>
    {#each modes as m (m)}
      <button
        class:active={session.viewMode === m}
        onclick={() => (session.viewMode = m)}
        title={m === 0 ? "the HID layer" : "the MIDI layer"}
      >
        mode {m}
        {#if session.target.kind === "live" && session.info?.activeMode === m}
          <!-- Which layer is live is a fact about the running config. Editing a
               stored profile, it would be pointing at a different config. -->
          <span class="live" title="the layer the board is in right now">●</span>
        {/if}
      </button>
    {/each}
  </nav>

  <Keypad {onpick} {selected} {faulted} />

  <div class="detail">
    {#if selected}
      <BindingEditor table={selected.table} index={selected.index} />
    {:else}
      <aside class="placeholder">
        <h2>Nothing picked</h2>
        <p>
          Choose a key or an encoder action on the board to change what it does
          in this layer.
        </p>
      </aside>
    {/if}
  </div>
</div>

<style>
  /*
   * Rail, board, editor. The board's column is bounded at both ends so it keeps
   * its shape -- it is a picture of a physical object, and letting it stretch
   * with the window is what made everything look out of true.
   */
  .bindings {
    display: grid;
    grid-template-columns: 168px minmax(340px, 420px) minmax(380px, 1fr);
    gap: 16px;
    align-items: start;
  }

  .rail {
    display: flex;
    flex-direction: column;
    gap: 2px;
    position: sticky;
    top: 16px;
  }

  .cap {
    font-size: 10px;
    text-transform: uppercase;
    letter-spacing: 0.06em;
    color: var(--muted);
    padding: 0 8px 6px;
  }

  .rail button {
    text-align: left;
    background: none;
    border-color: transparent;
    padding: 7px 10px;
  }

  .rail button:hover:not(:disabled) {
    background: var(--panel);
  }

  .rail button.active {
    background: var(--accent-dim);
    border-color: var(--accent);
  }

  .live {
    color: var(--ok);
    font-size: 9px;
    vertical-align: middle;
  }

  .detail {
    min-width: 0;
  }

  .placeholder {
    background: var(--panel);
    border: 1px dashed var(--line);
    border-radius: var(--radius);
    padding: 16px;
    color: var(--muted);
  }

  .placeholder h2 {
    margin: 0 0 4px;
    font-size: 15px;
    color: var(--text);
  }

  .placeholder p {
    margin: 0;
    font-size: 12px;
    max-width: 40ch;
  }

  /* Narrow windows: the rail lies down and the two panes stack under it. */
  @media (max-width: 1000px) {
    .bindings {
      grid-template-columns: minmax(0, 1fr);
    }

    .rail {
      position: static;
      flex-direction: row;
      align-items: center;
      gap: 6px;
    }

    .cap {
      padding: 0 4px 0 0;
    }
  }
</style>
