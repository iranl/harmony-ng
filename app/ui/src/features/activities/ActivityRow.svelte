<script lang="ts">
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import Menu, { type MenuItem } from '../../lib/components/Menu.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths } from '../../lib/icons/item-icons';
  import type { Activity, Device } from '../../lib/services/types';
  import { deviceNames } from './list';
  import { ROW_ICONS } from './row-icons';
  import { readSequence } from './sequence';

  export type ActivityAction = 'edit' | 'buttons' | 'icon' | 'duplicate' | 'up' | 'down' | 'delete';

  /**
   * One activity of the list (docs/UI_INVENTORY.md 6.03, 6.04): its devices and steps, Start or,
   * while it runs, Turn off, and for admins the menu of what can be done with it.
   */
  interface Props {
    activity: Activity;
    devices: readonly Device[];
    running: boolean;
    busy: boolean;
    canEdit: boolean;
    /** Whether a Harmony remote is paired, whose keys the Buttons entry edits. */
    hasRemote: boolean;
    first: boolean;
    last: boolean;
    onstart: () => void;
    onturnoff: () => void;
    onaction: (action: ActivityAction) => void;
  }

  let {
    activity,
    devices,
    running,
    busy,
    canEdit,
    hasRemote,
    first,
    last,
    onstart,
    onturnoff,
    onaction,
  }: Props = $props();

  const subtitle = $derived.by(() => {
    const names = deviceNames(activity, devices);
    const steps = t('activities.steps', {
      start: readSequence(activity.startSequence).length,
      stop: readSequence(activity.stopSequence).length,
    });
    return [
      running ? t('activities.running') : null,
      names.length > 0 ? names.join(', ') : t('activities.no_devices'),
      steps,
    ]
      .filter(Boolean)
      .join(' · ');
  });

  const items = $derived<MenuItem[]>([
    { id: 'edit', label: t('activities.edit') },
    ...(hasRemote ? [{ id: 'buttons', label: t('activities.buttons') }] : []),
    { id: 'icon', label: t('activities.change_icon') },
    { id: 'duplicate', label: t('activities.duplicate') },
    { id: 'up', label: t('activities.move_up'), disabled: first },
    { id: 'down', label: t('activities.move_down'), disabled: last },
    { id: 'delete', label: t('actions.delete') },
  ]);
</script>

<ListRow title={activity.name} {subtitle}>
  {#snippet leading()}
    <IconTile active={running}>
      {#snippet icon()}<Icon paths={activityIconPaths(activity)} />{/snippet}
    </IconTile>
  {/snippet}
  {#snippet trailing()}
    {#if running}
      <IconButton
        aria-label={t('activities.turn_off_name', { name: activity.name })}
        class="power"
        disabled={busy}
        onclick={onturnoff}
      >
        {#snippet icon()}<Icon paths={ROW_ICONS.power} size={20} />{/snippet}
      </IconButton>
    {:else}
      <IconButton
        aria-label={t('activities.start_name', { name: activity.name })}
        disabled={busy}
        onclick={onstart}
      >
        {#snippet icon()}<Icon paths={ROW_ICONS.play} size={20} />{/snippet}
      </IconButton>
    {/if}
    {#if canEdit}
      <Menu
        label={t('activities.more', { name: activity.name })}
        {items}
        onselect={(id) => onaction(id as ActivityAction)}
      >
        {#snippet trigger()}<Icon paths={ROW_ICONS.menu} size={20} />{/snippet}
      </Menu>
    {/if}
  {/snippet}
</ListRow>
