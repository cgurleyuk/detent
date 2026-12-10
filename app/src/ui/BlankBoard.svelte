<script lang="ts">
  /**
   * The board with nothing on it: what the page shows before one is connected.
   *
   * Pure picture -- no inputs, hidden from assistive tech -- because there is
   * nothing to bind yet. It is drawn from the same constants as Keypad, so the
   * outline is the real geometry rather than an illustration of a keypad: the
   * footprints are where the switches go, and the two encoders sit above the
   * right-hand columns, where they do.
   *
   * Each encoder is drawn as what gives the project its name: a ring of
   * detents, the clicks you feel when you turn it. On load the knobs step a
   * few of them, one each way -- the page's one unprompted motion.
   */
  import { BOARD_NAME, CONFIG_KEYS, ENC_COUNT, MATRIX_COLS } from "../proto/constants";

  const keys = Array.from({ length: CONFIG_KEYS }, (_, i) => i);
  const encoders = Array.from({ length: ENC_COUNT }, (_, e) => e);
</script>

<div class="frame" aria-hidden="true" style="--cols: {MATRIX_COLS}">
  <div class="row">
    {#each encoders as e (e)}
      <span class="enc" class:first={e === 0} class:back={e % 2 === 1}>
        <span class="ticks"></span>
        <span class="knob"></span>
      </span>
    {/each}
  </div>
  <div class="row">
    {#each keys as i (i)}
      <span class="foot"></span>
    {/each}
  </div>
  <span class="name mono">{BOARD_NAME}</span>
</div>

<style>
  /* The same corner brackets as the board on the Bindings page, over a faint
     dot grid: a display with nothing on it yet. */
  .frame {
    --b: 16px;
    --t: 2px;
    --c: var(--signal);
    background:
      linear-gradient(var(--c) 0 0) left top / var(--b) var(--t) no-repeat,
      linear-gradient(var(--c) 0 0) left top / var(--t) var(--b) no-repeat,
      linear-gradient(var(--c) 0 0) right top / var(--b) var(--t) no-repeat,
      linear-gradient(var(--c) 0 0) right top / var(--t) var(--b) no-repeat,
      linear-gradient(var(--c) 0 0) left bottom / var(--b) var(--t) no-repeat,
      linear-gradient(var(--c) 0 0) left bottom / var(--t) var(--b) no-repeat,
      linear-gradient(var(--c) 0 0) right bottom / var(--b) var(--t) no-repeat,
      linear-gradient(var(--c) 0 0) right bottom / var(--t) var(--b) no-repeat,
      radial-gradient(circle, var(--line) 1px, transparent 1.5px) 0 0 / 18px 18px,
      var(--panel);
    border: 1px solid var(--line);
    padding: 30px 30px 20px;
    display: flex;
    flex-direction: column;
    gap: 16px;
  }

  .row {
    display: grid;
    grid-template-columns: repeat(var(--cols), 1fr);
    gap: 12px;
  }

  .foot {
    aspect-ratio: 1;
    border-radius: var(--radius-cap);
    border: 1.5px dashed var(--line-strong);
    background: color-mix(in srgb, var(--bg) 60%, transparent);
  }

  .enc {
    position: relative;
    aspect-ratio: 1;
    width: 88%;
    justify-self: center;
  }

  .enc.first {
    grid-column: 3;
  }

  /* Twenty detents, 18 degrees apart, cut down to a thin ring. */
  .ticks {
    position: absolute;
    inset: 0;
    border-radius: 50%;
    background: repeating-conic-gradient(
      from -1.5deg,
      var(--signal) 0 3deg,
      transparent 3deg 18deg
    );
    mask: radial-gradient(circle, transparent 0 62%, #000 63% 71%, transparent 72%);
    opacity: 0.85;
  }

  /* The knob, with a pointer so its turning can be seen. */
  .knob {
    position: absolute;
    inset: 24%;
    border-radius: 50%;
    border: 1.5px solid var(--line-strong);
    background: var(--panel-raised);
    animation: click 1.2s steps(3, end) 500ms both;
  }

  .knob::after {
    content: "";
    position: absolute;
    left: 50%;
    top: 8%;
    width: 2px;
    height: 30%;
    margin-left: -1px;
    border-radius: 1px;
    background: var(--signal);
  }

  .back .knob {
    animation-name: click-back;
  }

  @keyframes click {
    from {
      transform: rotate(0deg);
    }
    to {
      transform: rotate(54deg);
    }
  }

  @keyframes click-back {
    from {
      transform: rotate(0deg);
    }
    to {
      transform: rotate(-54deg);
    }
  }

  .name {
    align-self: flex-end;
    font-size: 12px;
    color: var(--muted);
  }
</style>
