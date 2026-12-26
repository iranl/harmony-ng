<script lang="ts">
  import orderIcon from '@phosphor-icons/core/assets/regular/arrows-down-up.svg?raw';
  import { t } from '../i18n/index.svelte';
  import { phosphorPaths } from '../icons/phosphor';
  import Icon from './Icon.svelte';
  import IconButton from './IconButton.svelte';

  /** Beside the title of a list whose rows have no room for Move up and Move down: shows them. */
  let { pressed = $bindable() }: { pressed: boolean } = $props();

  const paths = phosphorPaths(orderIcon);
</script>

<IconButton
  aria-label={t('actions.reorder')}
  title={t('actions.reorder')}
  aria-pressed={pressed}
  variant={pressed ? 'solid' : 'ghost'}
  onclick={() => (pressed = !pressed)}
>
  {#snippet icon()}<Icon {paths} size={20} />{/snippet}
</IconButton>
