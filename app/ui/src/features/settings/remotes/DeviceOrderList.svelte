<script lang="ts">
  import moreIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Menu, { type MenuItem } from '../../../lib/components/Menu.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { movedId } from './device-order';

  /**
   * An order of devices on a touch remote (docs/API.md 7.6, "deviceOrder"): the remote's device
   * list, or an activity's devices on its card. Each row moves up or down by one; a move stores the
   * whole list as shown. The reset button, shown while the order is the slot's own, goes back to
   * the default order. Changes go out through `onchange`; the page saves the map.
   */
  interface Props {
    label: string;
    help: string;
    /** The devices in the order the remote shows them now. */
    rows: readonly { id: string; title: string }[];
    /** The slot has an order of its own here (not the default). */
    custom: boolean;
    resetLabel: string;
    empty: string;
    /** The whole new order, or null for the default. */
    onchange: (ids: string[] | null) => void;
  }

  let { label, help, rows, custom, resetLabel, empty, onchange }: Props = $props();

  const morePaths = phosphorPaths(moreIcon);

  function menuItems(index: number): MenuItem[] {
    return [
      { id: 'up', label: t('devices.move_up'), disabled: index === 0 },
      { id: 'down', label: t('devices.move_down'), disabled: index === rows.length - 1 },
    ];
  }

  function move(index: number, action: string): void {
    const ids = rows.map((row) => row.id);
    onchange(movedId(ids, index, action === 'up' ? -1 : 1));
  }
</script>

<section class="device-order">
  <SectionLabel {label} />
  <p class="note">{help}</p>
  {#if rows.length === 0}
    <p class="note">{empty}</p>
  {:else}
    <ListGroup {label}>
      {#each rows as row, index (row.id)}
        <ListRow title={row.title}>
          {#snippet trailing()}
            <Menu
              label={t('devices.more', { name: row.title })}
              items={menuItems(index)}
              onselect={(action) => move(index, action)}
            >
              {#snippet trigger()}<Icon paths={morePaths} size={20} />{/snippet}
            </Menu>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {/if}
  {#if custom}
    <div class="actions">
      <Button size="small" variant="text" onclick={() => onchange(null)}>{resetLabel}</Button>
    </div>
  {/if}
</section>

<style>
  .device-order {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
