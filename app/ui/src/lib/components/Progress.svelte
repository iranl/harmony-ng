<script lang="ts">
  export type ProgressVariant = 'indeterminate' | 'stepped';

  interface Props {
    label: string;
    variant?: ProgressVariant;
    value?: number;
    max?: number;
  }

  let { label, variant = 'indeterminate', value = 0, max = 100 }: Props = $props();

  const segmentCount = $derived(Math.max(1, Math.floor(max)));
  const current = $derived(Math.min(segmentCount, Math.max(0, Math.floor(value))));
  const segments = $derived(Array.from({ length: segmentCount }, (_, index) => index < current));
</script>

{#if variant === 'indeterminate'}
  <div class="progress indeterminate" role="progressbar" aria-label={label}>
    <span class="fill" aria-hidden="true"></span>
  </div>
{:else}
  <div
    class="progress stepped"
    role="progressbar"
    aria-label={label}
    aria-valuemin={0}
    aria-valuemax={segmentCount}
    aria-valuenow={current}
  >
    {#each segments as filled, index (index)}
      <span class="segment" class:filled aria-hidden="true"></span>
    {/each}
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

  .segment {
    flex: 1;
    border-radius: var(--radius-full);
    background: var(--key);
  }

  .segment.filled {
    background: var(--primary);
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
    .fill {
      animation: none;
      transform: none;
    }
  }
</style>
