<script lang="ts">
  /**
   * What is being edited, and how it gets onto the board.
   *
   * Two axes, and this bar owns both because they are one sentence: which
   * config the editor is pointed at, and what "write" therefore means.
   *
   * For the live config that is still the firmware's own two steps -- "Write"
   * applies to RAM and takes effect immediately, "Save" persists to a flash
   * slot -- and they stay separate here because they are separate on the
   * device. Collapsing them would leave someone unable to try a binding
   * without committing it.
   *
   * For a slot it is one step, because the device has one verb: SLOT_WRITE
   * puts the bytes in flash and the board goes on running whatever it was
   * running. The RAM/flash split has nothing to say about a profile that is not
   * loaded, so the Save control is not offered there -- and offering it would
   * be actively wrong, since SAVE persists the *live* config over the very
   * profile on screen.
   *
   * The target selector lives here rather than in DeviceBar because this is the
   * one component on every page, and because DeviceBar already shows the slot
   * the board is *running*. Two slot numbers in one bar meaning different
   * things would be worse than no indicator at all.
   */
  import { SLOT_NONE } from "../proto/constants";
  import { session, type Target } from "../state.svelte";

  const info = $derived(session.info);
  const target = $derived(session.target);
  const onSlot = $derived(target.kind === "slot");
  /** Only meaningful when `onSlot`; guarded at every use. */
  const slot = $derived(target.kind === "slot" ? target.slot : -1);

  /** The slot Save defaults to: the one the config came from, or the boot slot
   *  when it came from the compiled defaults. */
  const defaultSlot = $derived(
    info == null || info.activeSlot === SLOT_NONE ? (info?.bootSlot ?? 0) : info.activeSlot,
  );

  let saveSlot = $state<number | null>(null);
  const targetSlot = $derived(saveSlot ?? defaultSlot);

  const blocked = $derived(session.localFault !== null);
  const noStorage = $derived(info != null && !info.storageOk);
  /** True when the board is running the profile being edited. */
  const editingRunning = $derived(onSlot && info?.activeSlot === slot);

  /** A target change waiting on confirmation, because it throws edits away. */
  let confirming = $state<Target | null>(null);

  function chooseTarget(value: string): void {
    const next: Target = value === "live" ? { kind: "live" } : { kind: "slot", slot: +value };
    if (session.dirty) confirming = next;
    else void session.setTarget(next);
  }

  async function confirmed(): Promise<void> {
    const next = confirming;
    confirming = null;
    if (next) await session.setTarget(next);
  }

  function label(n: number): string {
    const entry = session.slots.find((s) => s.slot === n);
    const name = entry?.name ? ` — ${entry.name}` : "";
    const empty = entry && !entry.valid ? " (empty)" : "";
    const running = info?.activeSlot === n ? " · running" : "";
    return `slot ${n}${name}${empty}${running}`;
  }
</script>

<div class="bar" class:dirty={session.dirty} class:slot-target={onSlot}>
  <label class="target">
    editing
    <select
      value={target.kind === "live" ? "live" : String(slot)}
      onchange={(e) => chooseTarget(e.currentTarget.value)}
      disabled={session.busy}
    >
      <option value="live">the live config</option>
      {#each session.slots as s (s.slot)}
        <option value={String(s.slot)}>{label(s.slot)}</option>
      {/each}
    </select>
  </label>

  <div class="what">
    {#if onSlot && session.targetEmpty}
      <strong>Slot {slot} is empty.</strong>
      <span class="muted">
        Nothing is bound yet — build it up and write it, and the slot is created.
      </span>
    {:else if session.dirty && onSlot}
      <strong>Unsaved edits to slot {slot}.</strong>
      <span class="muted">
        The board is
        {#if editingRunning}
          still running the copy it loaded.
        {:else}
          running {info?.activeSlot === SLOT_NONE ? "its compiled defaults" : `slot ${info?.activeSlot}`}, untouched.
        {/if}
      </span>
    {:else if session.dirty}
      <strong>Unsaved edits.</strong>
      <span class="muted">Nothing has been sent to the board yet.</span>
    {:else if onSlot}
      <span class="muted">
        In step with slot {slot}.{editingRunning ? " The board is running this profile." : ""}
      </span>
    {:else}
      <span class="muted">In step with the board.</span>
    {/if}
  </div>

  <div class="actions">
    <button onclick={() => session.revert()} disabled={!session.dirty || session.busy}>
      {onSlot && session.targetEmpty ? "Start over" : "Discard"}
    </button>

    {#if onSlot}
      <button
        class="primary"
        onclick={() => session.writeToDevice()}
        disabled={!session.dirty || session.busy || blocked || noStorage}
        title={blocked
          ? "Something in this config would be refused"
          : noStorage
            ? "The board cannot write to flash"
            : `Put these bytes in slot ${slot}. What the board is running does not change.`}
      >
        {session.targetEmpty ? `Create slot ${slot}` : `Write to slot ${slot}`}
      </button>
    {:else}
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
          {#each session.slots as s (s.slot)}
            <option value={String(s.slot)}>
              slot {s.slot}{s.name ? ` — ${s.name}` : ""}{s.valid ? "" : " (empty)"}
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
    {/if}
  </div>
</div>

{#if confirming}
  <p class="banner">
    Switching to
    {confirming.kind === "live" ? "the live config" : `slot ${confirming.slot}`}
    discards the edits on screen. Nothing has been written to the board.
    <button class="primary" onclick={confirmed}>Discard and switch</button>
    <button onclick={() => (confirming = null)}>Keep editing</button>
  </p>
{/if}

{#if session.staleActive}
  <p class="banner">
    Slot {slot} now holds your edits, but the board is still running the copy it
    loaded earlier. Loading it drops any key that is held and silences any note
    that is sounding, so it is not done for you.
    <button class="primary" onclick={() => session.loadSlot(slot)}>Load it now</button>
    <button onclick={() => (session.staleActive = false)}>Leave it</button>
  </p>
{/if}

{#if session.drift}
  <p class="banner">
    {#if onSlot}
      Slot {slot} was written from somewhere else since it was read — a
      <code>save</code> at the CDC console, most likely. Writing now would discard that.
    {:else if session.driftSlot !== null}
      The board loaded profile {session.driftSlot} — a key bound to
      <code>slot</code> was pressed. What is on screen is the profile that was
      showing before, so writing now would put it into slot {session.driftSlot}.
    {:else}
      The board's config changed since it was read — most likely a
      <code>bind</code> typed at the CDC console. Writing now would discard that.
    {/if}
    <button onclick={() => session.reload()}>Re-read</button>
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
    flex-wrap: wrap;
    gap: 10px 18px;
    padding: 10px 14px 10px 16px;
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: var(--radius);
  }

  /* Unsaved edits: a magenta edge, the colour of the thing being edited. */
  .bar.dirty {
    box-shadow: inset 3px 0 0 var(--pick);
    border-color: var(--line-strong);
  }

  /* Off-live the surface itself changes, not just the words: this bar is the
     only thing on a Bindings page that says the edits are not going to the
     config the board is running. */
  .bar.slot-target {
    border-color: var(--signal);
    background: color-mix(in srgb, var(--signal) 7%, var(--panel));
  }

  .target {
    display: flex;
    align-items: center;
    gap: 8px;
    font-size: 13px;
    color: var(--muted);
  }

  .what {
    min-width: 0;
  }

  .actions {
    margin-left: auto;
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: 8px;
  }

  .sep {
    width: 1px;
    height: 24px;
    background: var(--line);
    margin: 0 4px;
  }

  .slot {
    display: flex;
    align-items: center;
    gap: 8px;
    font-size: 13px;
    color: var(--muted);
  }

  select {
    font: inherit;
    color: var(--text);
    background: var(--field);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 6px 8px;
  }

  .muted {
    color: var(--muted);
  }

  .banner {
    margin: 10px 0 0;
    padding: 10px 14px;
    border-radius: var(--radius);
    border-left: 3px solid var(--warn);
    background: color-mix(in srgb, var(--warn) 11%, var(--panel));
    display: flex;
    align-items: center;
    gap: 10px;
    flex-wrap: wrap;
  }

  .banner.error {
    border-left-color: var(--error);
    background: color-mix(in srgb, var(--error) 10%, var(--panel));
  }
</style>
