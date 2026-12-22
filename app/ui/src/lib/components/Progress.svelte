<script lang="ts" module>
  export type ProgressVariant = 'indeterminate' | 'stepped';

  /** Above this many steps one proportional fill replaces the per-step segments. */
  export const MAX_SEGMENTS = 20;
</script>

<script lang="ts">
  type Props =
    | { label: string; variant?: 'indeterminate'; value?: never; max?: never }
    | { label: string; variant: 'stepped'; value: number; max: number };

  let { label, variant = 'indeterminate', value = 0, max = 1 }: Props = $props();

  const total = $derived(Math.max(1, Math.floor(max)));
  const current = $derived(Math.min(total, Math.max(0, Math.floor(value))));
  const segmented = $derived(total <= MAX_SEGMENTS);
  const segments = $derived(
    segmented ? Array.from({ length: total }, (_, index) => index < current) : [],
  );
</script>

{#if variant === 'indeterminate'}
  <div class="progress indeterminate" role="progressbar" aria-label={label}>
    <span class="fill" aria-hidden="true"></span>
  </div>
{:else}
  <div
    class="progress stepped"
    class:continuous={!segmented}
    role="progressbar"
    aria-label={label}
    aria-valuemin={0}
    aria-valuemax={total}
    aria-valuenow={current}
  >
    {#if segmented}
      {#each segments as filled, index (index)}
        <span class="segment" class:filled aria-hidden="true"></span>
      {/each}
    {:else}
      <span
        class="segment filled ratio"
        style:width={`${(current / total) * 100}%`}
        aria-hidden="true"
      ></span>
    {/if}
  </div>
{/if}

<style>
  .progress {
    width: 100%;
  }

  .indeterminate {
    position: relative;
    height: 4px;
    overflow: hidden;
    border-radius: var(--radius-full);
    background: var(--key);
  }

  .fill {
    position: absolute;
    inset: 0 auto 0 0;
    width: 40%;
    border-radius: var(--radius-full);
    background: var(--primary);
    animation: indeterminate 1200ms var(--ease-standard) infinite;
  }

  .stepped {
    display: flex;
    gap: 2px;
    height: 8px;
  }

  .stepped.continuous {
    overflow: hidden;
    border-radius: var(--radius-full);
    background: var(--key);
  }

  .segment {
    flex: 1;
    border-radius: var(--radius-full);
    background: var(--key);
  }

  .segment.filled {
    background: var(--primary);
  }

  .segment.ratio {
    flex: none;
  }

  @keyframes indeterminate {
    from {
      transform: translateX(-100%);
    }

    to {
      transform: translateX(250%);
    }
  }

  @media (prefers-reduced-motion: reduce) {
    /* A still 40% fill would read as a value; a full, dimmed bar says "busy" without one. */
    .fill {
      width: 100%;
      opacity: 0.5;
      animation: none;
      transform: none;
    }
  }

  @media (forced-colors: active) {
    .indeterminate,
    .stepped.continuous,
    .segment {
      forced-color-adjust: none;
      outline: 1px solid CanvasText;
      background: Canvas;
    }

    .fill,
    .segment.filled {
      forced-color-adjust: none;
      background: Highlight;
    }
  }
</style>
