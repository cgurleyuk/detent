<script lang="ts">
  /**
   * Choosing a HID usage by name, by pressing the key, or by number.
   *
   * The number is still the truth -- this only ever calls back with one. The
   * raw field stays visible in the full form for the usages no list covers,
   * and because a config is a set of numbers and hiding them entirely would
   * make the app disagree with the console about what a binding is.
   */
  import {
    CONSUMER_GROUPS,
    KEY_GROUPS,
    consumerName,
    isModifierCode,
    isNamedConsumer,
    isNamedKey,
    keyName,
    modsFromEvent,
    usageFromCode,
  } from "../config/keynames";

  interface Props {
    /** The usage this control is showing. */
    usage: number;
    /** The modifier byte alongside it, or null when this control has none.
     *  A capture reports the modifiers that were held with the key. */
    mods?: number | null;
    /** Which usage page: keyboard, or the consumer page. */
    page?: "key" | "consumer";
    /** Drop the raw field, for the macro editor's tight rows. */
    compact?: boolean;
    onpick: (usage: number, mods: number | null) => void;
  }

  let { usage, mods = null, page = "key", compact = false, onpick }: Props = $props();

  const groups = $derived(page === "key" ? KEY_GROUPS : CONSUMER_GROUPS);
  const named = $derived(page === "key" ? isNamedKey(usage) : isNamedConsumer(usage));
  const name = $derived(page === "key" ? keyName(usage) : consumerName(usage));
  const max = $derived(page === "key" ? 0xff : 0xffff);

  let capturing = $state(false);
  let missed = $state<string | null>(null);
  let button = $state<HTMLButtonElement | null>(null);

  function choose(value: number): void {
    onpick(value, mods);
  }

  function arm(): void {
    capturing = !capturing;
    missed = null;
    // Firefox and Safari do not focus a button on click, and the handler below
    // only fires on the focused one.
    if (capturing) button?.focus();
  }

  /**
   * Take the next real keypress.
   *
   * On the button rather than on the window, so only the armed picker can
   * receive it: a macro has one of these per step, and a window listener on
   * each would let one keypress land in several cells at once. Losing focus
   * therefore doubles as cancelling.
   *
   * `preventDefault` is what stops Tab from moving focus and Space from
   * re-clicking the button while it is armed. Browser and OS shortcuts (Ctrl+W,
   * the GUI key on its own) are still taken by the host first; those are the
   * ones to pick from the list.
   */
  function grab(event: KeyboardEvent): void {
    if (!capturing) return;
    event.preventDefault();

    if (event.code === "Escape") {
      capturing = false;
      return;
    }
    // Ctrl+C arrives as Ctrl, then C. Wait for the one that is not a modifier.
    if (isModifierCode(event.code)) return;

    const captured = usageFromCode(event.code);
    if (captured === undefined) {
      missed = `${event.code} has no HID usage — pick it from the list.`;
      capturing = false;
      return;
    }

    onpick(captured, mods === null ? null : modsFromEvent(event));
    capturing = false;
  }
</script>

<div class="picker" class:compact>
  <select
    value={String(usage)}
    onchange={(e) => choose(Number(e.currentTarget.value))}
    title={name}
  >
    {#if !named}
      <!-- The current value is not in the list. Show it rather than snapping
           the control to something the config does not say. -->
      <option value={String(usage)}>{name} (raw)</option>
    {/if}
    <option value="0">nothing</option>
    {#each groups as group (group.label)}
      <optgroup label={group.label}>
        {#each group.keys as key (key.usage)}
          <option value={String(key.usage)}>{key.label}</option>
        {/each}
      </optgroup>
    {/each}
  </select>

  {#if page === "key"}
    <button
      bind:this={button}
      type="button"
      class="capture"
      class:armed={capturing}
      onclick={arm}
      onkeydown={grab}
      onblur={() => (capturing = false)}
      title="Press the key you want, on this keyboard"
    >
      {capturing ? "Press a key…" : "Capture"}
    </button>
  {/if}

  {#if !compact}
    <input
      class="raw mono"
      type="number"
      min="0"
      {max}
      value={usage}
      onchange={(e) => choose(e.currentTarget.valueAsNumber || 0)}
      title="the raw HID usage, as the console and a backup file hold it"
    />
  {/if}
</div>

{#if capturing}
  <small class="note">Listening. Escape cancels; modifiers count as held.</small>
{:else if missed}
  <small class="note">{missed}</small>
{/if}

<style>
  .picker {
    display: flex;
    align-items: center;
    gap: 6px;
    min-width: 0;
  }

  select {
    font: inherit;
    color: var(--text);
    background: var(--bg);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 6px 8px;
    flex: 1;
    min-width: 0;
  }

  /* A macro step's row sits on --bg, so its controls have to lift off it --
     the opposite way round from the binding editor's panel. */
  .compact select {
    font-size: 13px;
    padding: 4px 6px;
    max-width: 15ch;
    background: var(--panel);
  }

  .capture {
    padding: 5px 10px;
    font-size: 12px;
    white-space: nowrap;
  }

  .capture.armed {
    background: var(--accent-dim);
    border-color: var(--accent);
  }

  .raw {
    font: inherit;
    color: var(--text);
    background: var(--bg);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 6px 8px;
    width: 8ch;
    flex: none;
  }

  .note {
    color: var(--muted);
    font-size: 11px;
  }
</style>
