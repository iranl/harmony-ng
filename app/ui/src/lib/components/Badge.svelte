<script lang="ts" module>
  export interface BadgeProps {
    label: string;
    /** Lit, for a state that is on (an infrared alternative in use); dimmed otherwise. */
    active?: boolean;
    /** A small icon before the label (phosphorPaths), decoration only: the label says it. */
    icon?: readonly string[];
  }
</script>

<script lang="ts">
  import { PHOSPHOR_VIEWBOX } from '../icons/phosphor';

  let { label, active = false, icon }: BadgeProps = $props();
</script>

<span class="badge" class:active>
  {#if icon}<svg
      class="icon"
      viewBox={PHOSPHOR_VIEWBOX}
      width="14"
      height="14"
      fill="currentColor"
      aria-hidden="true"
      focusable="false"
    >
      {#each icon as d, index (index)}<path {d} />{/each}
    </svg>{/if}{label}
</span>

<style>
  .badge {
    display: inline-flex;
    align-items: center;
    gap: var(--space-1);
    min-height: 20px;
    padding: 0 var(--space-2);
    border: 1px solid var(--divider);
    border-radius: var(--radius-full);
    background: var(--key);
    color: var(--text-variant);
    font-size: var(--size-caption);
    line-height: 1.2;
  }

  .icon {
    flex: 0 0 auto;
  }

  .active {
    border-color: transparent;
    background: var(--primary-container);
    color: var(--on-primary-container);
  }
</style>
