<script lang="ts">
  /**
   * Saving a config to a file and bringing one back.
   *
   * A restore only fills the working copy; it still takes an explicit write to
   * put it anywhere. That is on purpose — opening a file should never be the
   * thing that changes what a key does.
   *
   * Both halves follow the editor's target without knowing it: `session.working`
   * is the profile on screen, so this saves and restores a stored slot exactly
   * as it does the live config. Only the wording has to say which.
   */
  import {
    BACKUP_EXTENSION,
    RestoreError,
    backupFilename,
    downloadConfig,
    readBackupFile,
    toBindCommands,
  } from "../config/backup";
  import { session } from "../state.svelte";

  let restoreError = $state<string | null>(null);
  let restored = $state(false);
  let copied = $state(false);
  let showCommands = $state(false);

  const config = $derived(session.working);
  const commands = $derived(config ? toBindCommands(config) : "");

  const target = $derived(session.target);
  const writeLabel = $derived(
    target.kind === "live" ? "Write to board" : `Write to slot ${target.slot}`,
  );

  function save(): void {
    if (!config) return;
    downloadConfig(
      config,
      backupFilename(
        session.info?.boardId ?? "board",
        new Date(),
        target.kind === "slot" ? target.slot : undefined,
      ),
    );
  }

  async function restore(event: Event): Promise<void> {
    const input = event.currentTarget as HTMLInputElement;
    const file = input.files?.[0];
    input.value = ""; // so picking the same file twice fires again
    if (!file) return;

    restoreError = null;
    restored = false;
    try {
      const bytes = await readBackupFile(file);
      // Into the working copy only. Nothing reaches the board without an
      // explicit write.
      session.working = bytes;
      restored = true;
    } catch (error) {
      restoreError = error instanceof RestoreError ? error.message : String(error);
    }
  }

  async function copyCommands(): Promise<void> {
    await navigator.clipboard.writeText(commands);
    copied = true;
    setTimeout(() => (copied = false), 2000);
  }
</script>

<section>
  <header>
    <h2>Backup</h2>
    <p class="muted">
      A <code>{BACKUP_EXTENSION}</code> file is the config exactly as the board holds
      it — the same {config?.length ?? 0} bytes, nothing wrapped around them. That
      is what makes a restore byte-identical, and it is the same file
      <code>scripts/detent_proto.py</code> reads and writes. This page acts on
      {target.kind === "live" ? "the live config" : `slot ${target.slot}`}, the
      same thing the editor is showing.
    </p>
  </header>

  <div class="row">
    <div class="action">
      <button class="primary" onclick={save} disabled={!config}>Save to a file</button>
      <span class="muted">
        Saves what is on screen, including any unsaved edits.
      </span>
    </div>

    <div class="action">
      <label class="filebutton">
        Restore from a file
        <input type="file" accept={BACKUP_EXTENSION} onchange={restore} />
      </label>
      <span class="muted">
        Loads into the editor only — nothing reaches the board until you write it.
      </span>
    </div>
  </div>

  {#if restoreError}
    <p class="banner error">{restoreError}</p>
  {:else if restored}
    <p class="banner ok">
      Loaded. Check it over, then <strong>{writeLabel}</strong> to apply it.
    </p>
  {/if}

  <hr />

  <div class="commands">
    <div class="row">
      <div class="action">
        <button onclick={() => (showCommands = !showCommands)} disabled={!config}>
          {showCommands ? "Hide" : "Show"} as console commands
        </button>
        <span class="muted">
          Every binding as a <code>bind</code> line, in exactly the syntax the
          console and <code>detent_proto.py</code> accept. Good for diffing two
          configs or pasting one into a terminal.
        </span>
      </div>
      {#if showCommands}
        <button onclick={copyCommands}>{copied ? "Copied" : "Copy"}</button>
      {/if}
    </div>

    {#if showCommands}
      <pre class="mono">{commands}</pre>
    {/if}
  </div>
</section>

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
    margin: 0 0 16px;
    font-size: 12px;
    max-width: 72ch;
  }

  .row {
    display: flex;
    gap: 32px;
    align-items: flex-start;
  }

  .action {
    display: flex;
    flex-direction: column;
    gap: 6px;
    max-width: 34ch;
  }

  .action .muted {
    font-size: 12px;
  }

  .filebutton {
    display: inline-block;
    background: var(--panel-raised);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 6px 12px;
    cursor: pointer;
    text-align: center;
  }

  .filebutton:hover {
    border-color: var(--accent-dim);
  }

  .filebutton input {
    display: none;
  }

  hr {
    border: 0;
    border-top: 1px solid var(--line);
    margin: 20px 0;
  }

  pre {
    margin: 12px 0 0;
    padding: 12px;
    background: var(--bg);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    max-height: 340px;
    overflow: auto;
    font-size: 12px;
    line-height: 1.45;
  }

  .banner {
    margin: 12px 0 0;
    padding: 8px 10px;
    border-radius: var(--radius);
    font-size: 12px;
  }
  .banner.error {
    background: color-mix(in srgb, var(--error) 16%, var(--panel));
  }
  .banner.ok {
    background: color-mix(in srgb, var(--ok) 16%, var(--panel));
  }

  .muted {
    color: var(--muted);
  }
</style>
