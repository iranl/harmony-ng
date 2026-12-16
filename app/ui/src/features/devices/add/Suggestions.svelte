<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';

  /** Names a creator's form can start from: a press fills the form with one. */
  interface Props {
    label: string;
    names: readonly string[];
    onpick: (name: string) => void;
    disabled?: boolean;
  }

  let { label, names, onpick, disabled = false }: Props = $props();
  const uid = $props.id();
  const labelId = `${uid}-label`;
</script>

<div class="suggestions" role="group" aria-labelledby={labelId}>
  <span class="label" id={labelId}>{label}</span>
  {#each names as name (name)}
    <Button variant="outlined" size="small" {disabled} onclick={() => onpick(name)}>{name}</Button>
  {/each}
</div>

<style>
  .suggestions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }

  .label {
    flex-basis: 100%;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
