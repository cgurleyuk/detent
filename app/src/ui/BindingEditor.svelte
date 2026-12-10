<script lang="ts">
  /**
   * What one input does, and how to change it.
   *
   * Two ways in, on purpose. The form is for people who do not want to learn a
   * syntax; the spec field is the console's own `bind` grammar, so a line
   * pasted from `d` or from `detent_proto.py dump` works here unchanged. They
   * stay in step because both write the same cell, and the field re-renders
   * from it.
   */
  import {
    ACTION,
    MACRO_SLOTS,
    MODE_COUNT,
    MODE_CYCLE,
    SLOT_NEXT,
    SLOT_PREV,
    STORAGE_SLOTS,
  } from "../proto/constants";
  import KeyPicker from "./KeyPicker.svelte";
  import { getCell, inputName, type Cell, type Table } from "../config/cells";
  import { GrammarError, formatAction, parseActionText } from "../config/grammar";
  import { validateAction } from "../config/validate";
  import { session } from "../state.svelte";

  interface Props {
    table: Table;
    index: number;
  }

  let { table, index }: Props = $props();

  const mode = $derived(session.viewMode);
  const cell = $derived.by((): Cell => {
    const config = session.working;
    return config
      ? getCell(config, table, mode, index)
      : { type: ACTION.NONE, arg8: 0, arg16: 0 };
  });

  /** The spec field's text. Kept separate from `cell` so that a half-typed
   *  value is not thrown away on every keystroke; it re-syncs whenever the cell
   *  changes underneath. */
  let specText = $state("");
  let specError = $state<string | null>(null);
  let lastSynced = $state("");

  $effect(() => {
    // $effect runs after the DOM updates, whenever something it read changed.
    // Here: re-fill the text field when the selected cell changes, without
    // clobbering what someone is in the middle of typing.
    const formatted = formatAction(cell);
    if (formatted !== lastSynced) {
      specText = formatted;
      lastSynced = formatted;
      specError = null;
    }
  });

  const kinds = [
    { type: ACTION.NONE, label: "nothing" },
    { type: ACTION.KEY, label: "key" },
    { type: ACTION.CONSUMER, label: "media key" },
    { type: ACTION.MACRO, label: "macro" },
    { type: ACTION.MIDI_NOTE, label: "MIDI note" },
    { type: ACTION.MIDI_CC, label: "MIDI CC" },
    { type: ACTION.MODE, label: "switch layer" },
    { type: ACTION.SLOT, label: "load profile" },
  ];

  /** The local mirror's opinion of this cell, for immediate feedback. */
  const localProblem = $derived(validateAction(cell, 0));

  /** Set when the *device* rejected this exact cell. */
  const deviceRejected = $derived(
    session.fault?.where.kind === "binding" &&
      session.fault.where.table === table &&
      session.fault.where.mode === mode &&
      session.fault.where.index === index,
  );

  function apply(next: Cell): void {
    session.editCell(table, mode, index, next);
  }

  function changeKind(type: number): void {
    // Reset the arguments rather than reinterpreting them: arg8 means
    // modifiers for a key and a CC number for a CC, and carrying one over as
    // the other produces a binding nobody asked for.
    apply({ type, arg8: 0, arg16: 0 });
  }

  function commitSpec(): void {
    try {
      apply(parseActionText(specText));
      specError = null;
    } catch (error) {
      specError = error instanceof GrammarError ? error.message : String(error);
    }
  }

  /** Numeric field -> cell, clamped to nothing: an out-of-range value is left
   *  in place and flagged, so the reason is visible rather than silently fixed.
   *  Same stance as the firmware's `config_validate`, which rejects rather than
   *  clamps. */
  function setArg(which: "arg8" | "arg16", value: number): void {
    apply({ ...cell, [which]: Number.isFinite(value) ? value : 0 });
  }
</script>

<aside>
  <header>
    <h2>{inputName(table, index)}</h2>
    <span class="muted">layer {mode}</span>
  </header>

  <label class="field">
    <span>does</span>
    <select value={cell.type} onchange={(e) => changeKind(Number(e.currentTarget.value))}>
      {#each kinds as kind (kind.type)}
        <option value={kind.type}>{kind.label}</option>
      {/each}
    </select>
  </label>

  {#if cell.type === ACTION.KEY}
    <div class="field">
      <span>key</span>
      <KeyPicker
        usage={cell.arg16}
        mods={cell.arg8}
        onpick={(usage, mods) => apply({ ...cell, arg16: usage, arg8: mods ?? cell.arg8 })}
      />
      <small>
        Pick it, or press <strong>Capture</strong> and then the key itself — that
        fills in the modifiers too. The number beside it is the raw HID usage.
      </small>
    </div>
    <fieldset class="mods">
      <legend>modifiers</legend>
      {#each [["ctrl", 0x01], ["shift", 0x02], ["alt", 0x04], ["gui", 0x08]] as [name, bit] (name)}
        <label>
          <input
            type="checkbox"
            checked={(cell.arg8 & (bit as number)) !== 0}
            onchange={(e) =>
              setArg("arg8", e.currentTarget.checked
                ? cell.arg8 | (bit as number)
                : cell.arg8 & ~(bit as number))}
          />
          {name}
        </label>
      {/each}
      <small>Left-hand modifiers. The right-hand ones are the high nibble.</small>
    </fieldset>
  {:else if cell.type === ACTION.CONSUMER}
    <div class="field">
      <span>media key</span>
      <KeyPicker
        page="consumer"
        usage={cell.arg16}
        onpick={(usage) => apply({ ...cell, arg16: usage })}
      />
      <small>
        A consumer-page usage — the keys a keyboard has above the number row.
        Any 16-bit value is legal, so anything not listed goes in by number.
      </small>
    </div>
  {:else if cell.type === ACTION.MACRO}
    <label class="field">
      <span>slot</span>
      <input
        type="number"
        min="0"
        max={MACRO_SLOTS - 1}
        value={cell.arg8}
        onchange={(e) => setArg("arg8", e.currentTarget.valueAsNumber)}
      />
    </label>
  {:else if cell.type === ACTION.MIDI_NOTE}
    <label class="field">
      <span>note</span>
      <input
        type="number"
        min="0"
        max="127"
        value={cell.arg16}
        onchange={(e) => setArg("arg16", e.currentTarget.valueAsNumber)}
      />
      <small>60 is middle C.</small>
    </label>
    <label class="field">
      <span>velocity</span>
      <input
        type="number"
        min="0"
        max="127"
        value={cell.arg8}
        onchange={(e) => setArg("arg8", e.currentTarget.valueAsNumber)}
      />
      <small>0 uses the config's default velocity.</small>
    </label>
  {:else if cell.type === ACTION.MIDI_CC}
    <label class="field">
      <span>CC number</span>
      <input
        type="number"
        min="0"
        max="127"
        value={cell.arg8}
        onchange={(e) => setArg("arg8", e.currentTarget.valueAsNumber)}
      />
    </label>
    <label class="field">
      <span>{table === "sw" ? "value while held" : "step per detent"}</span>
      <input
        type="number"
        min="0"
        max="127"
        value={cell.arg16}
        onchange={(e) => setArg("arg16", e.currentTarget.valueAsNumber)}
      />
      <small>
        {#if table === "sw"}
          Sent on press; 0 is sent on release.
        {:else}
          A detent has no release edge, so this is a step size, not a value.
        {/if}
      </small>
    </label>
  {:else if cell.type === ACTION.MODE}
    <label class="field">
      <span>go to</span>
      <select
        value={cell.arg8 === MODE_CYCLE ? "cycle" : String(cell.arg8)}
        onchange={(e) =>
          setArg("arg8", e.currentTarget.value === "cycle" ? MODE_CYCLE : Number(e.currentTarget.value))}
      >
        <option value="cycle">the next layer</option>
        {#each Array.from({ length: MODE_COUNT }, (_, m) => m) as m (m)}
          <option value={String(m)}>layer {m}</option>
        {/each}
      </select>
    </label>
  {:else if cell.type === ACTION.SLOT}
    <label class="field">
      <span>load</span>
      <select
        value={cell.arg8 === SLOT_NEXT
          ? "next"
          : cell.arg8 === SLOT_PREV
            ? "prev"
            : String(cell.arg8)}
        onchange={(e) => {
          const v = e.currentTarget.value;
          setArg("arg8", v === "next" ? SLOT_NEXT : v === "prev" ? SLOT_PREV : Number(v));
        }}
      >
        <option value="next">the next profile</option>
        <option value="prev">the previous profile</option>
        {#each Array.from({ length: STORAGE_SLOTS }, (_, i) => i) as i (i)}
          <option value={String(i)}>
            slot {i}{session.slots[i]?.name ? ` — ${session.slots[i]!.name}` : ""}
          </option>
        {/each}
      </select>
      <small>
        Loads that profile into RAM when this input fires. The boot slot is not
        changed, and unsaved edits in this app are replaced.
      </small>
    </label>
  {/if}

  <label class="field spec">
    <span>as a <code>bind</code> spec</span>
    <input
      class="mono"
      bind:value={specText}
      onchange={commitSpec}
      onblur={commitSpec}
      spellcheck="false"
    />
    <small>
      The console's own syntax — paste a line from <code>d</code> here, or copy
      this into the console.
    </small>
  </label>

  {#if specError}
    <p class="problem">{specError}</p>
  {:else if localProblem}
    <p class="problem">
      The board would refuse this: the argument is out of range for this action.
    </p>
  {:else if deviceRejected}
    <p class="problem">The board refused this cell: {session.fault?.text}.</p>
  {/if}
</aside>

<style>
  aside {
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 18px 20px 20px;
    display: flex;
    flex-direction: column;
    gap: 16px;
    min-width: 280px;
  }

  header {
    display: flex;
    align-items: baseline;
    gap: 10px;
    border-bottom: 1px solid var(--line);
    padding-bottom: 12px;
  }

  /* The input's console name, set large: it is what you would type at `bind`. */
  h2 {
    margin: 0;
    font-size: 21px;
    font-family: var(--mono);
    font-weight: 700;
  }

  .muted {
    color: var(--muted);
    font-size: 13px;
  }

  .field {
    display: flex;
    flex-direction: column;
    gap: 5px;
  }

  .field > span {
    font-size: 12px;
    font-weight: 700;
    color: var(--muted);
  }

  input,
  select {
    font: inherit;
    color: var(--text);
    background: var(--field);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 7px 9px;
  }

  input:hover,
  select:hover {
    border-color: var(--line-strong);
  }

  input[type="checkbox"] {
    width: auto;
    padding: 0;
    accent-color: var(--signal);
  }

  small {
    color: var(--muted);
    font-size: 12px;
    line-height: 1.45;
  }

  .mods {
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 8px 12px 10px;
    display: flex;
    flex-wrap: wrap;
    gap: 8px 14px;
  }

  .mods legend {
    font-size: 12px;
    font-weight: 700;
    color: var(--muted);
    padding: 0 4px;
  }

  .mods label {
    display: flex;
    align-items: center;
    gap: 5px;
    font-size: 13px;
  }

  .mods small {
    flex-basis: 100%;
  }

  /* The spec is the console's own line, so it sits on a strip of its own. */
  .spec {
    padding-top: 14px;
    border-top: 1px solid var(--line);
  }

  /* `font: inherit` above outranks the global .mono, so restate it. */
  .spec input {
    font-family: var(--mono);
    font-size: 15px;
  }

  .problem {
    margin: 0;
    padding: 9px 12px;
    border-radius: var(--radius);
    border-left: 3px solid var(--error);
    background: color-mix(in srgb, var(--error) 10%, var(--panel));
    font-size: 13px;
  }
</style>
