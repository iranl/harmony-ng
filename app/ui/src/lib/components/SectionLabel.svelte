<script lang="ts">
  interface Props {
    label: string;
    id?: string;
    /** Heading level: 3 inside a sheet or dialog whose own title is the h2. */
    level?: 2 | 3 | 4;
  }

  let { label, id, level = 2 }: Props = $props();
</script>

<svelte:element this={`h${level}`} class="section-label" {id}>{label}</svelte:element>

<style>
  .section-label {
    margin: 0 0 var(--space-2);
    color: var(--primary);
    font-family: var(--font-sans);
    font-size: var(--size-label);
    font-weight: 500;
    line-height: 1.3;
  }

  /* A page of several sections: each label starts a new one. */
  .section-label:not(:first-child) {
    margin-top: var(--space-6);
  }
</style>
