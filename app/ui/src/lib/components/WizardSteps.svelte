<script lang="ts">
  export interface WizardStep {
    id: string;
    label: string;
  }

  /**
   * The progress of a wizard (docs/UI_DESIGN.md 10.2): "Step n of m" and one segment per step.
   * A step already reached can be reopened from its segment; the ones after it cannot yet. Without
   * `onselect` none can: what they set is saved.
   */
  interface Props {
    /** Accessible name of the list of steps. */
    label: string;
    /** "Step 2 of 5", in the user's language. */
    counter: string;
    steps: WizardStep[];
    current: number;
    /** The last step that can be opened. */
    reachable: number;
    onselect?: (index: number) => void;
  }

  let { label, counter, steps, current, reachable, onselect }: Props = $props();
</script>

<nav class="wizard-steps" aria-label={label}>
  <p class="counter">{counter}</p>
  <ol class="segments">
    {#each steps as step, index (step.id)}
      <li class="segment-item">
        <button
          type="button"
          class="segment"
          class:done={index < current}
          class:current={index === current}
          aria-current={index === current ? 'step' : undefined}
          disabled={index > reachable || (!onselect && index !== current)}
          title={step.label}
          onclick={() => onselect?.(index)}
        >
          <span class="name">{step.label}</span>
        </button>
      </li>
    {/each}
  </ol>
</nav>

<style>
  .wizard-steps {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .counter {
    margin: 0;
    font-size: var(--size-overline);
    font-weight: 600;
    letter-spacing: 0.04em;
    text-transform: uppercase;
    color: var(--text-variant);
  }

  .segments {
    display: flex;
    gap: var(--space-1);
    margin: 0;
    padding: 0;
    list-style: none;
  }

  .segment-item {
    flex: 1;
    min-width: 0;
    container-type: inline-size;
  }

  /*
   * The touch target is the whole height; the bar is drawn at its bottom. Every segment is as tall
   * as the tallest name, so the bars stay level.
   */
  .segment {
    position: relative;
    width: 100%;
    height: 100%;
    min-height: var(--touch-min);
    padding: 0;
    border: 0;
    background: transparent;
    color: var(--text-variant);
    cursor: pointer;
  }

  .segment::after {
    position: absolute;
    right: 0;
    bottom: var(--space-2);
    left: 0;
    height: 4px;
    border-radius: var(--radius-full);
    background: var(--key-raised);
    content: '';
  }

  .segment.done::after,
  .segment.current::after {
    background: var(--primary);
  }

  .segment:disabled {
    cursor: default;
  }

  .name {
    display: block;
    padding-bottom: var(--space-4);
    font-size: var(--size-caption);
    line-height: 1.2;
  }

  /*
   * A segment too narrow for a word (a phone, a large text size) shows the bar alone: the counter
   * and the step's question say where the user is, and the name stays the button's name.
   */
  @container (max-width: 6rem) {
    .name {
      position: absolute;
      width: 1px;
      height: 1px;
      overflow: hidden;
      clip-path: inset(50%);
      white-space: nowrap;
    }
  }

  .segment.current .name {
    color: var(--text);
    font-weight: 600;
  }
</style>
