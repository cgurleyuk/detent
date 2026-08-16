<script lang="ts">
  import DeviceBar from "./ui/DeviceBar.svelte";
  import Keypad from "./ui/Keypad.svelte";
  import { session } from "./state.svelte";
</script>

<DeviceBar />

<main>
  {#if session.status === "connected"}
    <Keypad />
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
    max-width: 1000px;
    margin: 0 auto;
  }

  .empty {
    padding: 64px 24px;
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
