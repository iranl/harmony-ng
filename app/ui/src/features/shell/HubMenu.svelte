<script lang="ts">
  import caretIcon from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import type { Snippet } from 'svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import Menu from '../../lib/components/Menu.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { HubChoice } from './hub-choices';

  /**
   * Switches Hubs from any tab (docs/UI_DESIGN.md 6.2): the Hubs of this app, the active one
   * checked, and the way to the Hubs page.
   */
  interface Props {
    choices: readonly HubChoice[];
    onpick: (choice: HubChoice) => void;
    onmanage: () => void;
    /** What the button shows: the active Hub. */
    children: Snippet;
  }

  let { choices, onpick, onmanage, children }: Props = $props();

  const caretPaths = phosphorPaths(caretIcon);
  const MANAGE = 'manage';

  /** By position: the page's Hub has no id. */
  function select(id: string): void {
    if (id === MANAGE) onmanage();
    else onpick(choices[Number(id)]!);
  }
</script>

<div class="hub-menu">
  <Menu
    label={t('hubs.title')}
    align="start"
    items={[
      ...choices.map(({ name, active }, index) => ({
        id: String(index),
        label: name,
        checked: active,
      })),
      { id: MANAGE, label: t('remote.manage_hubs') },
    ]}
    onselect={select}
  >
    {#snippet trigger()}
      <span class="hub-menu__trigger">
        {@render children()}
        <span class="hub-menu__caret"><Icon paths={caretPaths} /></span>
      </span>
    {/snippet}
  </Menu>
</div>

<style>
  .hub-menu {
    min-width: 0;
    max-width: 100%;
  }

  .hub-menu :global(.button) {
    max-width: 100%;
    padding: 0 var(--space-1);
    color: var(--text-variant);
  }

  .hub-menu__trigger {
    display: flex;
    align-items: center;
    justify-content: center;
    gap: var(--space-1);
    min-width: 0;
    line-height: 1.2;
  }

  .hub-menu__caret {
    display: inline-flex;
    flex: 0 0 auto;
    width: 12px;
    height: 12px;
  }

  .hub-menu__caret :global(svg) {
    width: 100%;
    height: 100%;
  }
</style>
