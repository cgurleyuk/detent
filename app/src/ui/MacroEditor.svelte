<script lang="ts">
  /**
   * The sixteen macro slots, and the steps in each.
   *
   * A macro runs its steps in order and stops at the first MACRO_END, so the
   * list here is everything before that terminator; `writeMacro` puts it back
   * and clears the tail. Nothing is sent to the board until "Write to board" --
   * this only edits the working copy.
   */
  import { MACRO_DELAY_MAX_MS, MACRO_OP, MACRO_SLOTS, MACRO_STEPS } from "../proto/constants";
  import KeyPicker from "./KeyPicker.svelte";
  import { macroLength, readMacro, type Step } from "../config/cells";
  import { validateStep } from "../config/validate";
  import { session } from "../state.svelte";

  /** Which slot is open. Nothing outside this page cares which one. */
  let slot = $state(0);

  const config = $derived(session.working);
  const steps = $derived.by((): Step[] => (config ? readMacro(config, slot) : []));

  /** Slots that hold something, so the picker can show which are in use. */
  const lengths = $derived.by(() =>
    Array.from({ length: MACRO_SLOTS }, (_, i) => (config ? macroLength(config, i) : 0)),
  );

  const ops = [
    { op: MACRO_OP.TAP, label: "tap", hint: "press and release — two reports" },
    { op: MACRO_OP.PRESS, label: "press", hint: "hold down; something must release it" },
    { op: MACRO_OP.RELEASE, label: "release", hint: "let go of a key held earlier" },
    { op: MACRO_OP.DELAY, label: "wait", hint: "milliseconds, or a random range" },
    { op: MACRO_OP.CONSUMER, label: "media key", hint: "tapped, like a volume key" },
  ];

  const usesKeycode = (op: number) =>
    op === MACRO_OP.TAP || op === MACRO_OP.PRESS || op === MACRO_OP.RELEASE;

  function replace(index: number, next: Step): void {
    const list = steps.slice();
    list[index] = next;
    session.editMacro(slot, list);
  }

  function addStep(): void {
    if (steps.length >= MACRO_STEPS) return;
    session.editMacro(slot, [...steps, { type: MACRO_OP.TAP, arg8: 0, arg16: 0x04 }]);
  }

  function removeStep(index: number): void {
    session.editMacro(
      slot,
      steps.filter((_, i) => i !== index),
    );
  }

  function move(index: number, by: number): void {
    const to = index + by;
    if (to < 0 || to >= steps.length) return;
    const list = steps.slice();
    const [moved] = list.splice(index, 1);
    list.splice(to, 0, moved!);
    session.editMacro(slot, list);
  }

  function changeOp(index: number, op: number): void {
    // Reset the arguments: arg16 is a keycode for a tap and milliseconds for a
    // wait, and reinterpreting one as the other produces nonsense.
    const fresh: Step =
      op === MACRO_OP.DELAY
        ? { type: op, arg8: 0, arg16: 100 }
        : op === MACRO_OP.CONSUMER
          ? { type: op, arg8: 0, arg16: 0xe9 }
          : { type: op, arg8: 0, arg16: 0x04 };
    replace(index, fresh);
  }

  function setArg(index: number, which: "arg8" | "arg16" | "arg16b", value: number): void {
    const step = steps[index];
    if (!step) return;
    replace(index, { ...step, [which]: Number.isFinite(value) ? value : 0 });
  }

  function toggleMod(index: number, bit: number, on: boolean): void {
    const step = steps[index];
    if (!step) return;
    replace(index, { ...step, arg8: on ? step.arg8 | bit : step.arg8 & ~bit });
  }

  /** A step the board objected to, from an ERR_INVALID fault. */
  const faultedStep = $derived.by(() => {
    const where = session.fault?.where;
    return where?.kind === "macro" && where.slot === slot ? where.step : null;
  });

  $effect(() => {
    // Open the slot the board complained about.
    const where = session.fault?.where;
    if (where?.kind === "macro" && where.slot !== undefined) slot = where.slot;
  });
</script>

<section>
  <header>
    <h2>Macros</h2>
    <p class="muted">
      {MACRO_SLOTS} slots of up to {MACRO_STEPS} steps. A macro runs its steps in
      order; bind an input to one on the Bindings page to fire it.
    </p>
  </header>

  <div class="layout">
    <!-- A row of chips rather than a column: a 16-tall list would set the
         height of the whole page, and the page is wide enough for a row. -->
    <nav class="slots">
      {#each Array.from({ length: MACRO_SLOTS }, (_, i) => i) as i (i)}
        <button
          class:active={slot === i}
          class:used={(lengths[i] ?? 0) > 0}
          onclick={() => (slot = i)}
          title={lengths[i]
            ? `${lengths[i]} step${lengths[i] === 1 ? "" : "s"}`
            : "empty"}
        >
          <span class="mono">{i}</span>
          <span class="len">{lengths[i] || ""}</span>
        </button>
      {/each}
    </nav>

    <div class="steps">
      {#if steps.length === 0}
        <p class="muted empty">
          Slot {slot} is empty. A key bound to it does nothing.
        </p>
      {/if}

      <ol>
        {#each steps as step, i (i)}
          <li class:faulted={faultedStep === i} class:invalid={validateStep(step, 0) !== null}>
            <span class="ordinal mono">{i + 1}</span>

            <select
              value={step.type}
              onchange={(e) => changeOp(i, Number(e.currentTarget.value))}
            >
              {#each ops as { op, label, hint } (op)}
                <option value={op} title={hint}>{label}</option>
              {/each}
            </select>

            {#if usesKeycode(step.type)}
              <KeyPicker
                compact
                usage={step.arg16}
                mods={step.arg8}
                onpick={(usage, mods) =>
                  replace(i, { ...step, arg16: usage, arg8: mods ?? step.arg8 })}
              />
              <span class="mods">
                {#each [["ctrl", 0x01], ["shift", 0x02], ["alt", 0x04], ["gui", 0x08]] as [name, bit] (name)}
                  <label class="mod" title={name as string}>
                    <input
                      type="checkbox"
                      checked={(step.arg8 & (bit as number)) !== 0}
                      onchange={(e) =>
                        toggleMod(i, bit as number, e.currentTarget.checked)}
                    />
                    {(name as string).slice(0, 1)}
                  </label>
                {/each}
              </span>
            {:else if step.type === MACRO_OP.DELAY}
              <label>
                ms
                <input
                  type="number"
                  min="0"
                  max={MACRO_DELAY_MAX_MS}
                  value={step.arg16}
                  onchange={(e) => setArg(i, "arg16", e.currentTarget.valueAsNumber)}
                />
              </label>
              <!-- Blank is the off switch: an empty box reads as NaN, which
                   setArg stores as 0, which the firmware reads as an exact
                   wait. A value at or below the lower bound is left as typed
                   and shown red, the same as an over-max wait -- silently
                   emptying the box would throw away what someone just wrote. -->
              <label>
                to
                <input
                  type="number"
                  min="0"
                  max={MACRO_DELAY_MAX_MS}
                  placeholder="exact"
                  value={step.arg16b || ""}
                  onchange={(e) => setArg(i, "arg16b", e.currentTarget.valueAsNumber)}
                />
              </label>
              <small class="muted">
                {step.arg16b
                  ? "random, re-rolled every play"
                  : `max ${MACRO_DELAY_MAX_MS} ms`}
              </small>
            {:else if step.type === MACRO_OP.CONSUMER}
              <KeyPicker
                compact
                page="consumer"
                usage={step.arg16}
                onpick={(usage) => replace(i, { ...step, arg16: usage })}
              />
            {/if}

            <span class="row-actions">
              <button onclick={() => move(i, -1)} disabled={i === 0} title="Move up">↑</button>
              <button
                onclick={() => move(i, 1)}
                disabled={i === steps.length - 1}
                title="Move down">↓</button
              >
              <button onclick={() => removeStep(i)} title="Remove this step">✕</button>
            </span>
          </li>
        {/each}
      </ol>

      <div class="add">
        <button onclick={addStep} disabled={steps.length >= MACRO_STEPS}>Add a step</button>
        {#if steps.length >= MACRO_STEPS}
          <span class="muted">This slot is full.</span>
        {:else}
          <span class="muted">{MACRO_STEPS - steps.length} left</span>
        {/if}
        {#if steps.length > 0}
          <button class="clear" onclick={() => session.editMacro(slot, [])}>
            Clear the slot
          </button>
        {/if}
      </div>
    </div>
  </div>
</section>

<style>
  section {
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 20px;
  }

  h2 {
    margin: 0 0 6px;
    font-size: 21px;
  }

  header p {
    margin: 0 0 18px;
    font-size: 13px;
    max-width: 64ch;
  }

  .layout {
    display: flex;
    flex-direction: column;
    gap: 16px;
  }

  .slots {
    display: grid;
    /* A fixed sixteen rather than auto-fit: on a full-width page auto-fit
       stretches each chip to something the size of a button it is not. */
    grid-template-columns: repeat(16, minmax(40px, 1fr));
    max-width: 760px;
    gap: 4px;
  }

  /* An empty slot is a footprint, a used one is a cap -- the same picture
     the board uses for a bound key. */
  .slots button {
    display: flex;
    align-items: baseline;
    justify-content: center;
    gap: 4px;
    padding: 5px 6px;
    font-size: 13px;
    background: none;
    border: 1px dashed var(--line-strong);
    color: var(--muted);
  }

  .slots button.used {
    border-style: solid;
    border-color: var(--line);
    background: var(--panel-raised);
    color: var(--text);
    box-shadow: inset 0 -2px 0 rgb(0 0 0 / 0.3);
  }

  .slots button:hover:not(.active) {
    border-color: var(--line-strong);
  }

  .slots button.active {
    background: var(--pick);
    border: 1px solid var(--pick);
    color: var(--pick-ink);
    font-weight: 700;
  }

  .len {
    font-size: 11px;
    color: var(--macro);
  }

  .active .len {
    color: var(--pick-ink);
  }

  .steps {
    min-width: 0;
  }

  ol {
    list-style: none;
    margin: 0 0 14px;
    padding: 0;
    display: flex;
    flex-direction: column;
    gap: 6px;
  }

  li {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: 8px 10px;
    padding: 8px 10px;
    background: var(--panel-raised);
    border: 1px solid var(--line);
    border-radius: var(--radius);
  }

  li.invalid,
  li.faulted {
    border-color: var(--error);
    box-shadow: inset 3px 0 0 var(--error);
  }

  /* Real sequence numbers: a macro is played in this order. */
  .ordinal {
    color: var(--muted);
    font-size: 12px;
    min-width: 2ch;
    text-align: right;
  }

  label {
    display: flex;
    align-items: center;
    gap: 6px;
    font-size: 13px;
    color: var(--muted);
  }

  input,
  select {
    font: inherit;
    font-size: 13px;
    color: var(--text);
    background: var(--field);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 4px 6px;
  }

  input[type="number"] {
    width: 8ch;
  }

  input[type="checkbox"] {
    padding: 0;
    accent-color: var(--signal);
  }

  .mods {
    display: flex;
    gap: 8px;
  }

  /* C S A G: single-letter abbreviations, capitalised so they read as
     initials. The full name is in the tooltip. */
  .mod {
    gap: 2px;
    font-size: 12px;
    text-transform: uppercase;
  }

  .row-actions {
    margin-left: auto;
    display: flex;
    gap: 4px;
  }

  .row-actions button {
    padding: 2px 8px;
    font-size: 13px;
    line-height: 1.3;
    background: none;
    border-color: transparent;
  }

  .row-actions button:hover:not(:disabled) {
    background: var(--panel);
    border-color: var(--line);
  }

  .add {
    display: flex;
    align-items: center;
    gap: 12px;
    font-size: 13px;
  }

  .clear {
    margin-left: auto;
  }

  .empty {
    padding: 22px 0;
    font-size: 14px;
  }

  .muted {
    color: var(--muted);
  }
</style>
