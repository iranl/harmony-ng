<script lang="ts">
  interface Props {
    label: string;
  }

  let { label }: Props = $props();
</script>

<span class="badge">{label}</span>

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
</style>
