<script lang="ts" module>
  export interface IconChoice {
    /** The value stored when it is picked. */
    key: string;
    label: string;
    paths: readonly string[];
  }
</script>

<script lang="ts">
  import Icon from './Icon.svelte';

  /**
   * One icon among several (an activity's, a device's): radio buttons drawn as tiles, each with
   * its icon and its name, so the keyboard and screen readers treat them as one choice.
   */
  interface Props {
    /** Accessible name of the group. */
    label: string;
    choices: readonly IconChoice[];
    /** The key of the chosen icon. */
    value: string;
    onchange: (key: string) => void;
  }

  let { label, choices, value, onchange }: Props = $props();

  const name = $props.id();
</script>

<div class="grid" role="radiogroup" aria-label={label}>
  {#each choices as choice (choice.key)}
    <label class="tile" class:selected={choice.key === value}>
      <input
        class="radio"
        type="radio"
        {name}
        value={choice.key}
        checked={choice.key === value}
        onchange={() => onchange(choice.key)}
      />
      <Icon paths={choice.paths} />
      <span class="name">{choice.label}</span>
    </label>
  {/each}
</div>

<style>
  .grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(96px, 1fr));
    gap: var(--space-2);
  }

  .tile {
    position: relative;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: var(--space-1);
    min-height: 80px;
    padding: var(--space-2);
    border: 1px solid var(--divider);
    border-radius: var(--radius-chip);
    background: var(--key);
    color: var(--text);
    text-align: center;
    cursor: pointer;
  }

  .tile.selected {
    border-color: var(--primary);
    background: var(--primary-container);
    color: var(--on-primary-container);
  }

  .tile:focus-within {
    box-shadow: var(--focus-ring);
  }

  /* Kept in the accessibility tree and the tab order; the tile shows its state. */
  .radio {
    position: absolute;
    opacity: 0;
    pointer-events: none;
  }

  .name {
    font-size: var(--size-caption);
    line-height: 1.2;
    overflow-wrap: anywhere;
  }
</style>
