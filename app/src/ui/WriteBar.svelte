<script lang="ts">
  /**
   * Getting edits onto the board, in the two steps the firmware actually has.
   *
   * "Write" applies to RAM and takes effect immediately; "Save" persists to a
   * flash slot. They are separate here because they are separate on the device,
   * and collapsing them would leave someone unable to try a binding without
   * committing it — which is exactly the thing that makes a config editable at
   * all.
   */
  import { SLOT_NONE } from "../proto/constants";
  import { session } from "../state.svelte";

  const info = $derived(session.info);

  /** The slot Save defaults to: the one the config came from, or the boot slot
   *  when it came from the compiled defaults. */
  const defaultSlot = $derived(
    info == null || info.activeSlot === SLOT_NONE ? (info?.bootSlot ?? 0) : info.activeSlot,
  );

  let saveSlot = $state<number | null>(null);
  const targetSlot = $derived(saveSlot ?? defaultSlot);

  const blocked = $derived(session.localFault !== null);
</script>

<div class="bar" class:dirty={session.dirty}>
  <div class="what">
    {#if session.dirty}
      <strong>Unsaved edits.</strong>
      <span class="muted">Nothing has been sent to the board yet.</span>
    {:else}
      <span class="muted">In step with the board.</span>
    {/if}
  </div>

  <div class="actions">
    <button onclick={() => session.revert()} disabled={!session.dirty || session.busy}>
      Discard
    </button>
    <button
      class="primary"
      onclick={() => session.writeToDevice()}
      disabled={!session.dirty || session.busy || blocked}
      title={blocked ? "Something in this config would be refused" : "Apply to the board's RAM"}
    >
      Write to board
    </button>

    <span class="sep"></span>

    <label class="slot">
      save to
      <select
        value={String(targetSlot)}
        onchange={(e) => (saveSlot = Number(e.currentTarget.value))}
      >
        {#each session.slots as slot (slot.slot)}
          <option value={String(slot.slot)}>
            slot {slot.slot}{slot.name ? ` — ${slot.name}` : ""}{slot.valid ? "" : " (empty)"}
          </option>
        {/each}
      </select>
    </label>
    <button
      onclick={() => session.saveToSlot(targetSlot)}
      disabled={session.busy || session.dirty}
      title={session.dirty
        ? "Write to the board first — Save persists what the board is running, not your edits"
        : "Persist the running config to flash"}
    >
      Save
    </button>
  </div>
</div>

{#if session.drift}
  <p class="banner">
    {#if session.driftSlot !== null}
      The board loaded profile {session.driftSlot} — a key bound to
      <code>slot</code> was pressed. What is on screen is the profile that was
      showing before, so writing now would put it into slot {session.driftSlot}.
    {:else}
      The board's config changed since it was read — most likely a
      <code>bind</code> typed at the CDC console. Writing now would discard that.
    {/if}
    <button onclick={() => session.reload()}>Re-read the board</button>
    <button onclick={() => session.writeToDevice(true)}>Overwrite anyway</button>
  </p>
{/if}

{#if session.localFault}
  <p class="banner error">
    This config would be refused, so writing is disabled. Fix the highlighted
    input first.
  </p>
{/if}

<style>
  .bar {
    display: flex;
    align-items: center;
    gap: 16px;
    padding: 10px 16px;
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: var(--radius);
  }

  .bar.dirty {
    border-color: var(--accent-dim);
  }

  .actions {
    margin-left: auto;
    display: flex;
    align-items: center;
    gap: 8px;
  }

  .sep {
    width: 1px;
    height: 22px;
    background: var(--line);
    margin: 0 4px;
  }

  .slot {
    display: flex;
    align-items: center;
    gap: 6px;
    font-size: 12px;
    color: var(--muted);
  }

  select {
    font: inherit;
    color: var(--text);
    background: var(--bg);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 5px 8px;
  }

  .muted {
    color: var(--muted);
  }

  .banner {
    margin: 10px 0 0;
    padding: 10px 12px;
    border-radius: var(--radius);
    background: color-mix(in srgb, var(--warn) 16%, var(--panel));
    display: flex;
    align-items: center;
    gap: 10px;
    flex-wrap: wrap;
  }

  .banner.error {
    background: color-mix(in srgb, var(--error) 16%, var(--panel));
  }
</style>
