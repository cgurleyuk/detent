<script lang="ts">
  /**
   * The four flash profile slots.
   *
   * Metadata only, and that is a firmware limit rather than a choice: no verb
   * reads a slot's payload without LOADing it over the live config, so showing
   * what a slot contains would mean overwriting what is running to look at it.
   * A read-without-load verb is on the list; until then this says what it knows
   * and does not pretend otherwise.
   */
  import { SLOT_NONE } from "../proto/constants";
  import { session } from "../state.svelte";

  /** Which slot's name is being edited, and the text so far. */
  let renaming = $state<number | null>(null);
  let draftName = $state("");

  /** A destructive action waiting on confirmation: erasing, or loading over
   *  unsaved edits. */
  let confirming = $state<{ slot: number; what: "erase" | "load" | "use" } | null>(null);

  const info = $derived(session.info);

  function startRename(slot: number, current: string): void {
    renaming = slot;
    draftName = current;
  }

  async function commitRename(): Promise<void> {
    const slot = renaming;
    renaming = null;
    if (slot !== null) await session.renameSlot(slot, draftName);
  }

  /** Loading throws away local edits, so ask first when there are any. */
  function requestLoad(slot: number, what: "load" | "use"): void {
    if (session.dirty) {
      confirming = { slot, what };
    } else {
      void (what === "load" ? session.loadSlot(slot) : session.useSlot(slot));
    }
  }

  async function confirmed(): Promise<void> {
    const pending = confirming;
    confirming = null;
    if (!pending) return;
    if (pending.what === "erase") await session.eraseSlot(pending.slot);
    else if (pending.what === "load") await session.loadSlot(pending.slot);
    else await session.useSlot(pending.slot);
  }
</script>

<section>
  <header>
    <h2>Profile slots</h2>
    <p class="muted">
      Four sectors of flash, one config each. The board loads the boot slot at
      power-on; everything else is a place to keep a config you might come back
      to.
    </p>
  </header>

  {#if info && !info.storageOk}
    <p class="banner error">
      This board cannot use flash — the firmware image has grown into the config
      region, so every slot action will refuse.
    </p>
  {/if}

  <table>
    <thead>
      <tr>
        <th>slot</th>
        <th>name</th>
        <th>state</th>
        <th>writes</th>
        <th></th>
      </tr>
    </thead>
    <tbody>
      {#each session.slots as slot (slot.slot)}
        <tr class:active={slot.isActive}>
          <td class="mono">{slot.slot}</td>

          <td>
            {#if renaming === slot.slot}
              <!-- svelte-ignore a11y_autofocus -->
              <input
                bind:value={draftName}
                maxlength="16"
                autofocus
                onblur={commitRename}
                onkeydown={(e) => {
                  if (e.key === "Enter") commitRename();
                  if (e.key === "Escape") renaming = null;
                }}
              />
            {:else}
              <button
                class="rename"
                onclick={() => startRename(slot.slot, slot.name)}
                disabled={session.busy}
                title="Rename this slot"
              >
                {slot.name || "—"}
              </button>
            {/if}
          </td>

          <td class="state">
            {#if slot.valid}
              <span class="tag ok">saved</span>
            {:else}
              <span class="muted">empty</span>
            {/if}
            {#if slot.isBoot}
              <span class="tag boot" title="loaded at power-on">boots</span>
            {/if}
            {#if slot.isActive}
              <span class="tag active" title="the config running right now">running</span>
            {/if}
          </td>

          <td class="mono muted">{slot.valid ? slot.seq : ""}</td>

          <td class="actions">
            <button onclick={() => session.saveToSlot(slot.slot)} disabled={session.busy}>
              Save here
            </button>
            <button
              onclick={() => requestLoad(slot.slot, "load")}
              disabled={session.busy || !slot.valid}
            >
              Load
            </button>
            <button
              onclick={() => requestLoad(slot.slot, "use")}
              disabled={session.busy || !slot.valid || slot.isBoot}
              title="Load it and make it the slot that boots"
            >
              Boot from this
            </button>
            <button
              onclick={() => (confirming = { slot: slot.slot, what: "erase" })}
              disabled={session.busy || !slot.valid}
            >
              Erase
            </button>
          </td>
        </tr>
      {/each}
    </tbody>
  </table>

  <footer>
    <span class="muted">
      Running:
      {#if info?.activeSlot === SLOT_NONE}
        the compiled defaults, not a slot
      {:else}
        slot {info?.activeSlot}
      {/if}
    </span>
    <button
      onclick={() =>
        session.dirty
          ? (confirming = { slot: -1, what: "load" })
          : session.restoreDefaults()}
      disabled={session.busy}
      title="Reload the firmware's built-in config. RAM only — nothing is written to flash."
    >
      Restore compiled defaults
    </button>
  </footer>
</section>

{#if confirming}
  <div class="confirm">
    <p>
      {#if confirming.what === "erase"}
        Erase slot {confirming.slot}? The config saved there is gone for good.
      {:else if confirming.slot === -1}
        Restore the compiled defaults? Your unsaved edits will be lost.
      {:else}
        Load slot {confirming.slot}? Your unsaved edits will be lost.
      {/if}
    </p>
    <div>
      <button onclick={() => (confirming = null)}>Cancel</button>
      <button
        class="primary"
        onclick={() =>
          confirming?.slot === -1
            ? ((confirming = null), session.restoreDefaults())
            : confirmed()}
      >
        {confirming.what === "erase" ? "Erase" : "Go ahead"}
      </button>
    </div>
  </div>
{/if}

<style>
  section {
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 16px;
  }

  h2 {
    margin: 0 0 4px;
    font-size: 15px;
  }

  header p {
    margin: 0 0 12px;
    font-size: 12px;
    max-width: 60ch;
  }

  table {
    width: 100%;
    border-collapse: collapse;
  }

  th {
    text-align: left;
    font-size: 11px;
    text-transform: uppercase;
    letter-spacing: 0.04em;
    color: var(--muted);
    font-weight: 600;
    padding: 4px 8px;
    border-bottom: 1px solid var(--line);
  }

  td {
    padding: 8px;
    border-bottom: 1px solid var(--line);
    vertical-align: middle;
  }

  tr.active {
    background: color-mix(in srgb, var(--accent) 7%, transparent);
  }

  .actions {
    display: flex;
    gap: 6px;
    justify-content: flex-end;
    flex-wrap: wrap;
  }

  .actions button {
    padding: 4px 8px;
    font-size: 12px;
  }

  .rename {
    background: none;
    border: 1px dashed transparent;
    padding: 4px 6px;
    text-align: left;
  }

  .rename:hover:not(:disabled) {
    border-color: var(--line);
  }

  input {
    font: inherit;
    color: var(--text);
    background: var(--bg);
    border: 1px solid var(--accent);
    border-radius: var(--radius);
    padding: 4px 6px;
    width: 16ch;
  }

  .state {
    display: flex;
    gap: 6px;
    align-items: center;
  }

  .tag {
    font-size: 10px;
    text-transform: uppercase;
    letter-spacing: 0.04em;
    padding: 2px 5px;
    border-radius: 3px;
    border: 1px solid currentColor;
  }
  .tag.ok {
    color: var(--ok);
  }
  .tag.boot {
    color: var(--warn);
  }
  .tag.active {
    color: var(--accent);
  }

  .muted {
    color: var(--muted);
  }

  footer {
    display: flex;
    align-items: center;
    justify-content: space-between;
    margin-top: 12px;
    font-size: 12px;
  }

  .banner.error {
    margin: 0 0 12px;
    padding: 8px 10px;
    border-radius: var(--radius);
    background: color-mix(in srgb, var(--error) 16%, var(--panel));
    font-size: 12px;
  }

  .confirm {
    position: fixed;
    inset: 0;
    display: grid;
    place-content: center;
    gap: 16px;
    background: color-mix(in srgb, var(--bg) 80%, transparent);
    padding: 24px;
  }

  .confirm p {
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 20px;
    margin: 0;
    max-width: 44ch;
  }

  .confirm div {
    display: flex;
    gap: 8px;
    justify-content: flex-end;
  }
</style>
