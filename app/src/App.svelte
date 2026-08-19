<script lang="ts">
  /**
   * Three panes, left to right: where you are, the board, and what you are
   * editing.
   *
   * The board sits in the middle and stays there whichever section is open, so
   * an input is always in the same place on screen and clicking one always
   * means the same thing. Sections swap the right-hand pane only.
   */
  import Backup from "./ui/Backup.svelte";
  import BindingEditor from "./ui/BindingEditor.svelte";
  import DeviceBar from "./ui/DeviceBar.svelte";
  import Keypad from "./ui/Keypad.svelte";
  import MacroEditor from "./ui/MacroEditor.svelte";
  import SlotManager from "./ui/SlotManager.svelte";
  import WriteBar from "./ui/WriteBar.svelte";
  import { MODE_COUNT } from "./proto/constants";
  import type { Table } from "./config/cells";
  import { session } from "./state.svelte";

  type Section = "bindings" | "macros" | "slots" | "backup";
  const sections: { id: Section; label: string; hint: string }[] = [
    { id: "bindings", label: "Bindings", hint: "what each input does" },
    { id: "macros", label: "Macros", hint: "the sixteen macro slots" },
    { id: "slots", label: "Slots", hint: "the four flash profiles" },
    { id: "backup", label: "Backup", hint: "save and restore a config file" },
  ];

  let section = $state<Section>("bindings");

  /** Which input the editor is showing. Null until something is picked. */
  let selected = $state<{ table: Table; index: number } | null>(null);

  /** Which macro the Macros section is editing. It lives here rather than
   *  inside MacroEditor because the board pane marks the keys bound to it. */
  let macroSlot = $state(0);

  const modes = Array.from({ length: MODE_COUNT }, (_, m) => m);

  /** Clicking an input means "work on this input", whatever section is open. */
  function pick(table: Table, index: number): void {
    selected = { table, index };
    section = "bindings";
  }

  // A cell the board objected to, so the grid can mark it. `locate()` turned
  // the fault's byte offset back into this.
  const faulted = $derived.by(() => {
    const where = session.fault?.where;
    if (where?.kind !== "binding") return null;
    return { table: where.table!, mode: where.mode!, index: where.index! };
  });

  $effect(() => {
    // Disconnecting should not leave the editor pointing at a config that is
    // no longer there.
    if (session.status !== "connected") selected = null;
  });

  $effect(() => {
    // A rejection is more useful with the offending cell already open, and on
    // the section that shows it.
    const where = session.fault?.where;
    if (where?.kind === "binding" && where.table !== undefined && where.index !== undefined) {
      section = "bindings";
      selected = { table: where.table, index: where.index };
      session.viewMode = where.mode ?? session.viewMode;
    } else if (where?.kind === "macro") {
      section = "macros";
    }
  });
</script>

<DeviceBar />

{#if session.status === "connected"}
  <main class="app">
    <nav class="rail">
      <span class="cap">Sections</span>
      {#each sections as s (s.id)}
        <button class:active={section === s.id} onclick={() => (section = s.id)} title={s.hint}>
          {s.label}
        </button>
      {/each}

      <span class="cap layer">Layer</span>
      {#each modes as m (m)}
        <button
          class:active={session.viewMode === m}
          onclick={() => (session.viewMode = m)}
          title={m === 0 ? "the HID layer" : "the MIDI layer"}
        >
          mode {m}
          {#if session.info?.activeMode === m}
            <span class="live" title="the layer the board is in right now">●</span>
          {/if}
        </button>
      {/each}
    </nav>

    <Keypad
      onpick={pick}
      {selected}
      {faulted}
      markMacro={section === "macros" ? macroSlot : null}
    />

    <div class="detail">
      {#if section === "bindings"}
        {#if selected}
          <BindingEditor table={selected.table} index={selected.index} />
        {:else}
          <aside class="placeholder">
            <h2>Nothing picked</h2>
            <p>
              Choose a key or an encoder action on the board to change what it
              does in this layer.
            </p>
          </aside>
        {/if}
      {:else if section === "macros"}
        <MacroEditor bind:slot={macroSlot} />
      {:else if section === "slots"}
        <SlotManager />
      {:else}
        <Backup />
      {/if}
    </div>

    <div class="write">
      <WriteBar />
    </div>
  </main>
{:else}
  <main class="app empty-shell">
    <div class="empty">
      <h1>Configure your detent</h1>
      <p>
        Connect the board over USB and pick it from the browser's device chooser.
        Nothing is written to it until you ask.
      </p>
      <p class="muted">
        No board to hand? <button onclick={() => session.connectMock()}>
          Try a simulated one
        </button> — it behaves exactly like the firmware, refusals included.
      </p>
    </div>
  </main>
{/if}

<style>
  .app {
    max-width: 1320px;
    margin: 0 auto;
    padding: 16px 16px 32px;

    /*
     * Rail, board, editor. The board's column is bounded at both ends so it
     * keeps its shape -- it is a picture of a physical object, and letting it
     * stretch with the window is what made everything look out of true.
     */
    display: grid;
    grid-template-columns: 168px minmax(340px, 420px) minmax(380px, 1fr);
    gap: 16px;
    align-items: start;
  }

  .empty-shell {
    display: block;
  }

  .write {
    grid-column: 1 / -1;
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

  .cap.layer {
    padding-top: 18px;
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
    .app {
      grid-template-columns: minmax(0, 1fr);
    }

    .rail {
      position: static;
      flex-direction: row;
      flex-wrap: wrap;
      align-items: center;
      gap: 6px;
    }

    .cap,
    .cap.layer {
      padding: 0 4px 0 0;
    }
  }

  .empty {
    padding: 48px 8px;
    max-width: 520px;
  }

  .empty h1 {
    font-size: 22px;
    margin: 0 0 12px;
  }

  .muted {
    color: var(--muted);
  }
</style>
