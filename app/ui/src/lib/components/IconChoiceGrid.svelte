<script lang="ts" module>
  export interface IconChoice {
    /** The value stored when it is picked. */
    key: string;
    label: string;
    /** Drawn when there is no image, or while it fails to load. */
    paths: readonly string[];
    /** A second line under the name: the stored file, which tells apart icons of one name. */
    detail?: string;
    /** An image the Hub serves (an uploaded or a stock icon), drawn in place of the paths. */
    image?: string;
    /** Offers a delete button (an uploaded icon), when the grid has `ondelete`. */
    deletable?: boolean;
  }
</script>

<script lang="ts">
  import trash from '@phosphor-icons/core/assets/regular/trash.svg?raw';
  import { SvelteSet } from 'svelte/reactivity';
  import { phosphorPaths } from '../icons/phosphor';
  import { appHubHttp } from '../services/app-hub';
  import type { HubImageHttp } from '../services/hub-images';
  import HubImage from './HubImage.svelte';
  import Icon from './Icon.svelte';
  import IconButton from './IconButton.svelte';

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
    /** Deletes a `deletable` choice; its button is named by `deleteLabel`. */
    ondelete?: (choice: IconChoice) => void;
    deleteLabel?: (choice: IconChoice) => string;
    /** The Hub the images are on. */
    http?: HubImageHttp;
  }

  let {
    label,
    choices,
    value,
    onchange,
    ondelete,
    deleteLabel,
    http = appHubHttp,
  }: Props = $props();

  const name = $props.id();
  const trashPaths = phosphorPaths(trash);
  /** Images that did not load: their paths are drawn instead. */
  const broken = new SvelteSet<string>();
</script>

<div class="grid" role="radiogroup" aria-label={label}>
  {#each choices as choice (choice.key)}
    <div class="cell">
      <label class="tile" class:selected={choice.key === value}>
        <input
          class="radio"
          type="radio"
          {name}
          value={choice.key}
          checked={choice.key === value}
          onchange={() => onchange(choice.key)}
        />
        {#if choice.image && !broken.has(choice.image)}
          <!-- On a dark square, as the remote's screen shows it: most icons are white. -->
          <span class="frame">
            <HubImage
              src={choice.image}
              alt=""
              size={24}
              {http}
              onerror={() => broken.add(choice.image!)}
            />
          </span>
        {:else}
          <Icon paths={choice.paths} />
        {/if}
        <span class="name">{choice.label}</span>
        {#if choice.detail}<span class="detail">{choice.detail}</span>{/if}
      </label>
      {#if ondelete && choice.deletable}
        <IconButton
          class="delete"
          variant="ghost"
          aria-label={deleteLabel?.(choice) ?? choice.label}
          onclick={() => ondelete(choice)}
        >
          {#snippet icon()}<Icon paths={trashPaths} size={20} />{/snippet}
        </IconButton>
      {/if}
    </div>
  {/each}
</div>

<style>
  .grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(96px, 1fr));
    gap: var(--space-2);
  }

  .cell {
    position: relative;
    display: grid;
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

  .frame {
    display: grid;
    place-items: center;
    width: 32px;
    height: 32px;
    border-radius: var(--radius-chip);
    background: var(--nav);
  }

  :global([data-theme='light']) .frame {
    background: var(--inverse);
  }

  .name,
  .detail {
    font-size: var(--size-caption);
    line-height: 1.2;
    overflow-wrap: anywhere;
  }

  .detail {
    color: var(--text-variant);
  }

  .selected .detail {
    color: inherit;
  }

  /* In the tile's corner, clear of its name. */
  .cell :global(.delete) {
    position: absolute;
    top: 0;
    right: 0;
  }
</style>
