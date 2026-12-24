<script lang="ts">
  import downIcon from '@phosphor-icons/core/assets/regular/arrow-down.svg?raw';
  import upIcon from '@phosphor-icons/core/assets/regular/arrow-up.svg?raw';
  import { t } from '../i18n/index.svelte';
  import { phosphorPaths } from '../icons/phosphor';
  import Icon from './Icon.svelte';
  import IconButton from './IconButton.svelte';

  /** Move up and Move down, on a row of a list the user orders (docs/UI_DESIGN.md 6.2). */
  interface Props {
    /** The name of the row. */
    name: string;
    first: boolean;
    last: boolean;
    onmove: (delta: -1 | 1) => void;
  }

  let { name, first, last, onmove }: Props = $props();

  const upPaths = phosphorPaths(upIcon);
  const downPaths = phosphorPaths(downIcon);
</script>

<!-- A move at the end of the list stays focusable: the row that gets there keeps the focus. -->
{#snippet move(delta: -1 | 1, label: string, paths: readonly string[], unavailable: boolean)}
  <IconButton
    variant="ghost"
    size="small"
    aria-label={label}
    title={label}
    aria-disabled={unavailable || undefined}
    onclick={() => {
      if (!unavailable) onmove(delta);
    }}
  >
    {#snippet icon()}<Icon {paths} size={20} />{/snippet}
  </IconButton>
{/snippet}

<span class="moves">
  {@render move(-1, t('activities.move_up_name', { name }), upPaths, first)}
  {@render move(1, t('activities.move_down_name', { name }), downPaths, last)}
</span>

<style>
  .moves {
    display: inline-flex;
  }

  .moves :global([aria-disabled='true']) {
    background: transparent;
    opacity: 0.38;
    cursor: not-allowed;
  }
</style>
