<script lang="ts">
  /**
   * The shell: the connection bar, the four pages, and the write bar.
   *
   * Sections are tabs across the top rather than entries in a rail, because
   * they are the top-level choice and picking one replaces the whole panel
   * below. Only Bindings edits a single input, so only Bindings shows the board
   * and the layer switcher -- the other three have no use for either.
   */
  import Backup from "./ui/Backup.svelte";
  import BindingsPage from "./ui/BindingsPage.svelte";
  import DeviceBar from "./ui/DeviceBar.svelte";
  import MacroEditor from "./ui/MacroEditor.svelte";
  import SlotManager from "./ui/SlotManager.svelte";
  import WriteBar from "./ui/WriteBar.svelte";
  import type { Table } from "./config/cells";
  import { session } from "./state.svelte";

  type Section = "bindings" | "macros" | "slots" | "backup";
  const sections: { id: Section; label: string }[] = [
    { id: "bindings", label: "Bindings" },
    { id: "macros", label: "Macros" },
    { id: "slots", label: "Slots" },
    { id: "backup", label: "Backup" },
  ];

  let section = $state<Section>("bindings");

  /** Which input the editor is showing. Null until something is picked.
   *
   *  It lives here rather than in BindingsPage because switching tabs unmounts
   *  that component -- a pick has to survive a glance at Macros. */
  let selected = $state<{ table: Table; index: number } | null>(null);

  function pick(table: Table, index: number): void {
    selected = { table, index };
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
    // Nor should switching to another config: the same cell in a different
    // profile is a different binding, and the editor pane would go on showing
    // the old one until something else was clicked.
    session.target;
    selected = null;
  });

  $effect(() => {
    // A rejection is more useful with the offending cell already open, and on
    // the page that shows it.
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
  <nav class="tabs">
    <div class="tabs-inner">
      {#each sections as s (s.id)}
        <button class:active={section === s.id} onclick={() => (section = s.id)}>
          {s.label}
        </button>
      {/each}
    </div>
  </nav>

  <main class="app">
    {#if section === "bindings"}
      <BindingsPage {selected} {faulted} onpick={pick} />
    {:else}
      <div class="page">
        {#if section === "macros"}
          <MacroEditor />
        {:else if section === "slots"}
          <SlotManager onedit={() => (section = "bindings")} />
        {:else}
          <Backup />
        {/if}
      </div>
    {/if}

    <WriteBar />
  </main>
{:else}
  <main class="app">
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
    display: flex;
    flex-direction: column;
    gap: 16px;
  }

  /*
   * Full-bleed like the connection bar above it, so the two read as one piece
   * of chrome; the inner wrapper is what lines the tabs up with the page.
   */
  .tabs {
    background: var(--panel);
    border-bottom: 1px solid var(--line);
  }

  .tabs-inner {
    max-width: 1320px;
    margin: 0 auto;
    padding: 0 16px;
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }

  /* Underlined rather than filled: these are pages, not another list of
     buttons, and the filled pill is what the layer rail uses. */
  .tabs button {
    background: none;
    border: none;
    border-bottom: 2px solid transparent;
    border-radius: 0;
    padding: 10px 14px;
    color: var(--muted);
  }

  .tabs button:hover:not(:disabled) {
    color: var(--text);
  }

  .tabs button.active {
    color: var(--text);
    border-bottom-color: var(--accent);
  }

  /* The three pages that are a single card. A slots table or a macro step row
     is no more readable at 1320px, and the left edge stays under the tabs. */
  .page {
    max-width: 1000px;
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
