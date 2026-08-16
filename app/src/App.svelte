<script lang="ts">
  import BindingEditor from "./ui/BindingEditor.svelte";
  import DeviceBar from "./ui/DeviceBar.svelte";
  import Keypad from "./ui/Keypad.svelte";
  import WriteBar from "./ui/WriteBar.svelte";
  import type { Table } from "./config/cells";
  import { session } from "./state.svelte";

  /** Which input the editor is showing. Null until something is picked. */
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
    // A rejection is more useful with the offending cell already open.
    const where = session.fault?.where;
    if (where?.kind === "binding" && where.table !== undefined && where.index !== undefined) {
      selected = { table: where.table, index: where.index };
      session.viewMode = where.mode ?? session.viewMode;
    }
  });
</script>

<DeviceBar />

<main>
  {#if session.status === "connected"}
    <div class="workspace">
      <div class="board">
        <Keypad onpick={pick} {selected} {faulted} />
      </div>
      {#if selected}
        <BindingEditor table={selected.table} index={selected.index} />
      {:else}
        <aside class="placeholder">
          <p>Pick a key or an encoder action to change what it does.</p>
        </aside>
      {/if}
    </div>

    <div class="write">
      <WriteBar />
    </div>
  {:else}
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
  {/if}
</main>

<style>
  main {
    max-width: 1100px;
    margin: 0 auto;
    padding: 0 16px 32px;
  }

  .workspace {
    display: flex;
    gap: 20px;
    align-items: flex-start;
  }

  .board {
    flex: 1;
    min-width: 0;
  }

  .placeholder {
    background: var(--panel);
    border: 1px dashed var(--line);
    border-radius: var(--radius);
    padding: 16px;
    min-width: 280px;
    color: var(--muted);
    margin-top: 16px;
  }

  .write {
    margin-top: 8px;
  }

  .empty {
    padding: 64px 8px;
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
