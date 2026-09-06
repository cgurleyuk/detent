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
    <strong>detent</strong>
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
      <span>mode <strong>{info.activeMode}</strong></span>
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

  <div class="actions">
    {#if session.status === "connected"}
      <button onclick={() => session.reload()} disabled={session.busy}>Re-read</button>
      <button onclick={() => session.disconnect()}>Disconnect</button>
    {:else}
      <button class="primary" onclick={() => session.connect()} disabled={!supported}>
        Connect
      </button>
      <button onclick={() => session.connectMock()}>Try a simulated board</button>
    {/if}
  </div>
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
    gap: 20px;
    padding: 10px 16px;
    background: var(--panel);
    border-bottom: 1px solid var(--line);
  }

  .identity {
    display: flex;
    align-items: center;
    gap: 8px;
  }

  .facts {
    display: flex;
    align-items: center;
    gap: 14px;
    color: var(--muted);
  }

  .actions {
    margin-left: auto;
    display: flex;
    gap: 8px;
  }

  .dot {
    width: 8px;
    height: 8px;
    border-radius: 50%;
    display: inline-block;
  }
  .dot.ok {
    background: var(--ok);
  }
  .dot.off {
    background: var(--line);
  }
  .dot.pending {
    background: var(--warn);
  }

  .model {
    font-size: 12px;
    color: var(--text);
  }

  .board {
    color: var(--muted);
    font-size: 12px;
  }

  .muted {
    color: var(--muted);
  }

  .tag {
    font-size: 11px;
    text-transform: uppercase;
    letter-spacing: 0.04em;
    padding: 2px 6px;
    border-radius: 4px;
    border: 1px solid currentColor;
  }
  .tag.mock {
    color: var(--accent);
  }
  .tag.warn {
    color: var(--warn);
  }
  .tag.dirty {
    color: var(--accent);
  }
  .tag.editing {
    color: var(--accent);
  }

  .banner {
    margin: 0;
    padding: 10px 16px;
    border-bottom: 1px solid var(--line);
  }
  .banner.error {
    background: color-mix(in srgb, var(--error) 14%, var(--panel));
    color: var(--text);
  }
</style>
