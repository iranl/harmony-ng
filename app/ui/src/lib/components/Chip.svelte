<script lang="ts">
  export type ChipVariant = 'state' | 'filter';

  interface Props {
    label: string;
    variant?: ChipVariant;
    selected?: boolean;
    disabled?: boolean;
    onchange?: (selected: boolean) => void;
  }

  let {
    label,
    variant = 'state',
    selected = $bindable(false),
    disabled = false,
    onchange,
  }: Props = $props();

  function toggle(): void {
    if (disabled) {
      return;
    }

    selected = !selected;
    onchange?.(selected);
  }
</script>

{#if variant === 'filter'}
  <button
    type="button"
    class="chip filter"
    class:selected
    aria-pressed={selected}
    {disabled}
    onclick={toggle}
  >
    {label}
  </button>
{:else}
  <span class="chip state">{label}</span>
{/if}

<style>
  .chip {
    display: inline-flex;
    align-items: center;
    gap: var(--space-1);
    min-height: 32px;
    padding: 0 var(--space-3);
    border: 1px solid transparent;
    border-radius: var(--radius-full);
    font-family: var(--font-sans);
    font-size: var(--size-caption);
    font-weight: 500;
    line-height: 1;
    white-space: nowrap;
  }

  .state {
    background: var(--key);
    color: var(--text);
  }

  /*
   * The filter chip keeps its 32 px look; this transparent layer makes the hit area at least
   * 48 x 48 px. It reaches 8 px above and below the chip, so wrapped chip rows need a row gap
   * of 16 px or the lower chip takes clicks meant for the upper one. A chip narrower than 48 px
   * reaches sideways too, so such chips need a column gap of 8 px.
   */
  .filter {
    position: relative;
  }

  .filter::before {
    content: '';
    position: absolute;
    /* From the padding box (the border is not part of 100%), so the layer is 48 px on both axes. */
    inset: min(0px, calc((100% - var(--touch-min)) / 2));
  }

  .filter {
    background: transparent;
    border-color: var(--outline);
    color: var(--text-variant);
    cursor: pointer;
  }

  .filter.selected {
    background: var(--primary-container);
    border-color: var(--primary);
    color: var(--on-primary-container);
  }

  @media (hover: hover) {
    .filter:not(:disabled):hover {
      background: var(--key);
      color: var(--text);
    }
  }

  .filter:disabled {
    opacity: 0.38;
    cursor: not-allowed;
  }

  @media (forced-colors: active) {
    /* Forced colours reset the fill and border that mark the selected chip. */
    .filter.selected {
      forced-color-adjust: none;
      background: Highlight;
      border-color: Highlight;
      color: HighlightText;
    }

    /* With forced-color-adjust off, the theme's hover fill and focus ring would win here. */
    .filter.selected:not(:disabled):hover {
      background: Highlight;
      color: HighlightText;
    }

    .filter.selected:focus-visible {
      outline-color: Highlight;
      box-shadow: none;
    }
  }
</style>
