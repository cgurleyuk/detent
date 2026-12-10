<script lang="ts">
  /**
   * The connection bar: connect, what is connected, and what it is doing.
   *
   * `session` is imported directly rather than passed in as a prop. There is
   * exactly one board being edited, and threading it through every component
   * would be ceremony without a payoff.
   */
  import { SLOT_NONE } from "../proto/constants";
  import { session } from "../state.svelte";
  import { webhidSupported } from "../proto/webhid";

  const supported = webhidSupported();

  // $derived recomputes whenever anything it read changes. No dependency list
  // to keep in sync -- Svelte works that out from what actually got read.
  const info = $derived(session.info);
  const slotLabel = $derived(
    info == null
      ? ""
      : info.activeSlot === SLOT_NONE
        ? "compiled defaults"
        : `slot ${info.activeSlot}`,
  );
</script>

<header>
  <div class="identity">
    <strong class="wordmark">detent</strong>
    {#if session.status === "connected" && info}
      <span class="dot ok" title="connected"></span>
      <!-- Which board, then which unit. A firmware built before board_name
           existed sends nothing, and then the unique ID is all there is. -->
      {#if info.boardName}
        <span class="model">{info.boardName}</span>
      {/if}
      <span class="mono board" title="the flash unique ID">{info.boardId}</span>
      {#if session.isMock}
        <span class="tag mock">simulated</span>
      {/if}
    {:else if session.status === "connecting"}
      <span class="dot pending"></span>
      <span class="muted">connecting…</span>
    {:else}
      <span class="dot off"></span>
      <span class="muted">not connected</span>
    {/if}
  </div>

  {#if session.status === "connected" && info}
    <div class="facts">
      <span>layer <strong>{info.activeMode}</strong></span>
      <span>{slotLabel}</span>
      {#if !info.storageOk}
        <span class="tag warn" title="the firmware image has grown into the config region">
          no storage
        </span>
      {/if}
      {#if !info.inputIdle}
        <span class="tag warn" title="a key is held or a macro is playing">busy</span>
      {/if}
      {#if session.target.kind === "slot"}
        <!-- Only shown off-live, so absence means "you are editing what the
             board is running" and the exceptional case is loud on every page.
             The slot number here is the one being *edited*; the one beside it
             is the one being run, and they are allowed to differ. -->
        <span class="tag editing" title="the editor is pointed at a stored profile">
          editing slot {session.target.slot}
        </span>
      {/if}
      {#if session.dirty}
        <span class="tag dirty">unsaved edits</span>
      {/if}
    </div>
  {/if}

  <!-- Connecting lives on the page below while nothing is connected, as
       its one call to action; this bar only carries what to do with a board
       you already have. -->
  {#if session.status === "connected"}
    <div class="actions">
      <button onclick={() => session.reload()} disabled={session.busy}>Re-read</button>
      <button onclick={() => session.disconnect()}>Disconnect</button>
    </div>
  {/if}
</header>

{#if !supported}
  <p class="banner error">
    This browser has no WebHID. It needs Chrome, Edge or another Chromium browser,
    on <code>https</code> or <code>localhost</code> — Firefox and Safari do not
    implement it, and a page opened from <code>file://</code> is not a secure
    context. The simulated board still works here.
  </p>
{/if}

{#if session.error}
  <p class="banner error">{session.error}</p>
{/if}

<style>
  header {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: 8px 22px;
    min-height: 52px;
    padding: 8px 20px;
    background: var(--panel);
    border-bottom: 1px solid var(--line);
  }

  .identity {
    display: flex;
    align-items: center;
    gap: 9px;
  }

  .wordmark {
    font-size: 17px;
    letter-spacing: -0.01em;
    margin-right: 6px;
  }

  .facts {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: 6px 14px;
    color: var(--muted);
    font-size: 13px;
  }

  .facts strong {
    color: var(--text);
  }

  .actions {
    margin-left: auto;
    display: flex;
    gap: 8px;
  }

  /* An LED, not a bullet: lit when there is a board, dark when there is not. */
  .dot {
    width: 8px;
    height: 8px;
    border-radius: 50%;
    display: inline-block;
  }
  .dot.ok {
    background: var(--ok);
    box-shadow: 0 0 8px var(--ok);
  }
  .dot.off {
    background: var(--line);
  }
  .dot.pending {
    background: var(--warn);
  }

  .model {
    font-size: 13px;
    color: var(--text);
  }

  .board {
    color: var(--muted);
    font-size: 12px;
  }

  .muted {
    color: var(--muted);
  }

  /* Status, not labels: round, tinted, sentence case. */
  .tag {
    font-size: 12px;
    padding: 1px 9px;
    border-radius: 999px;
    background: color-mix(in srgb, currentColor 12%, transparent);
  }
  .tag.mock {
    color: var(--muted);
  }
  .tag.warn {
    color: var(--warn);
  }
  /* Unsaved edits are the thing being edited, so they wear its colour. */
  .tag.dirty {
    color: var(--pick);
  }
  .tag.editing {
    color: var(--signal);
  }

  .banner {
    margin: 0;
    padding: 10px 20px;
    border-bottom: 1px solid var(--line);
  }
  .banner.error {
    background: color-mix(in srgb, var(--error) 12%, var(--panel));
    color: var(--text);
  }
</style>
