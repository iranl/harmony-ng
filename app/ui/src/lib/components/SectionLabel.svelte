<script lang="ts">
  interface Props {
    label: string;
    id?: string;
  }

  let { label, id }: Props = $props();
</script>

<h2 class="section-label" {id}>{label}</h2>

<style>
  .section-label {
    margin: 0 0 var(--space-2);
    color: var(--primary);
    font-family: var(--font-sans);
    font-size: var(--size-label);
    font-weight: 500;
    line-height: 1.3;
  }
</style>
