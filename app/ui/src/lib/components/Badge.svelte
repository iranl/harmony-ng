<script lang="ts" module>
  export interface BadgeProps {
    label: string;
    /** Lit, for a state that is on (an infrared alternative in use); dimmed otherwise. */
    active?: boolean;
  }
</script>

<script lang="ts">
  let { label, active = false }: BadgeProps = $props();
</script>

<span class="badge" class:active>{label}</span>

<style>
  .badge {
    display: inline-flex;
    align-items: center;
    min-height: 20px;
    padding: 0 var(--space-2);
    border: 1px solid var(--divider);
    border-radius: var(--radius-full);
    background: var(--key);
    color: var(--text-variant);
    font-size: var(--size-caption);
    line-height: 1;
    white-space: nowrap;
  }

  .active {
    border-color: transparent;
    background: var(--primary-container);
    color: var(--on-primary-container);
  }
</style>
