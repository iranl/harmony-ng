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

  /* The filter chip keeps its 32 px look; this transparent layer makes the hit area 48 px. */
  .filter {
    position: relative;
  }

  .filter::before {
    content: '';
    position: absolute;
    inset: calc((32px - var(--touch-min)) / 2) 0;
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
</style>
