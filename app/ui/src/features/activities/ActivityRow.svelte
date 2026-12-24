<script lang="ts">
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ItemIcon from '../../lib/components/ItemIcon.svelte';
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
   * while it runs, Turn off, and for admins what can be done with it: the row opens the editor, the
   * main actions are icons on an expanded window, away from Start, with the rest in the menu, and
   * elsewhere they are all in the menu, in the same order.
   */
  interface Props {
    activity: Activity;
    devices: readonly Device[];
    running: boolean;
    busy: boolean;
    canEdit: boolean;
    /** Whether the row has room for its main actions beside the menu. */
    expanded: boolean;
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
    expanded,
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

  const changeIcon = $derived<MenuItem>({ id: 'icon', label: t('activities.change_icon') });
  const everything = $derived<MenuItem[]>([
    { id: 'edit', label: t('activities.edit') },
    ...(hasRemote ? [{ id: 'buttons', label: t('activities.buttons') }] : []),
    changeIcon,
    { id: 'up', label: t('activities.move_up'), disabled: first },
    { id: 'down', label: t('activities.move_down'), disabled: last },
    { id: 'duplicate', label: t('activities.duplicate') },
    { id: 'delete', label: t('actions.delete') },
  ]);
</script>

<!-- A move at the end of the list stays focusable: the row that gets there keeps the focus. -->
{#snippet tool(
  action: 'edit' | 'buttons' | 'up' | 'down' | 'duplicate',
  label: string,
  unavailable = false,
)}
  <IconButton
    variant="ghost"
    size="small"
    aria-label={label}
    title={label}
    aria-disabled={unavailable || undefined}
    onclick={() => {
      if (!unavailable) onaction(action);
    }}
  >
    {#snippet icon()}<Icon paths={ROW_ICONS[action]} size={20} />{/snippet}
  </IconButton>
{/snippet}

{#snippet menu(items: MenuItem[])}
  <Menu
    label={t('activities.more', { name: activity.name })}
    {items}
    onselect={(id) => onaction(id as ActivityAction)}
  >
    {#snippet trigger()}<Icon paths={ROW_ICONS.menu} size={20} />{/snippet}
  </Menu>
{/snippet}

<ListRow
  title={activity.name}
  {subtitle}
  href={canEdit ? `#/activities/${encodeURIComponent(activity.id)}/edit` : undefined}
>
  {#snippet leading()}
    <IconTile active={running}>
      {#snippet icon()}
        <ItemIcon icon={activity.icon} paths={activityIconPaths(activity)} />
      {/snippet}
    </IconTile>
  {/snippet}
  {#snippet trailing()}
    <span class="actions">
      {#if running}
        <IconButton
          aria-label={t('activities.turn_off_name', { name: activity.name })}
          title={t('activities.turn_off_name', { name: activity.name })}
          class="power"
          size={expanded ? 'small' : 'default'}
          disabled={busy}
          onclick={onturnoff}
        >
          {#snippet icon()}<Icon paths={ROW_ICONS.power} size={20} />{/snippet}
        </IconButton>
      {:else}
        <IconButton
          aria-label={t('activities.start_name', { name: activity.name })}
          title={t('activities.start_name', { name: activity.name })}
          size={expanded ? 'small' : 'default'}
          disabled={busy}
          onclick={onstart}
        >
          {#snippet icon()}<Icon paths={ROW_ICONS.play} size={20} />{/snippet}
        </IconButton>
      {/if}
      {#if canEdit && expanded}
        <span class="tools">
          {@render tool('edit', t('activities.edit_name', { name: activity.name }))}
          {#if hasRemote}
            {@render tool('buttons', t('activities.buttons_name', { name: activity.name }))}
          {/if}
          {@render tool('up', t('activities.move_up_name', { name: activity.name }), first)}
          {@render tool('down', t('activities.move_down_name', { name: activity.name }), last)}
          {@render tool('duplicate', t('activities.duplicate_name', { name: activity.name }))}
          {@render menu([changeIcon])}
        </span>
        <IconButton
          aria-label={t('activities.delete_name', { name: activity.name })}
          title={t('activities.delete_name', { name: activity.name })}
          class="power"
          size="small"
          onclick={() => onaction('delete')}
        >
          {#snippet icon()}<Icon paths={ROW_ICONS.delete} size={20} />{/snippet}
        </IconButton>
      {:else if canEdit}
        {@render menu(everything)}
      {/if}
    </span>
  {/snippet}
</ListRow>

<style>
  /* The row opens the editor: a click that just misses the first button does nothing. */
  .actions {
    display: inline-flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: flex-end;
    margin-left: var(--space-2);
  }

  /* Room on both sides: a click that misses an icon neither starts the activity nor deletes it. */
  .tools {
    display: inline-flex;
    align-items: center;
    margin: 0 var(--space-5);
  }

  /* As wide as the icons beside it. */
  .tools :global([aria-haspopup='menu']) {
    width: var(--touch-min);
    padding: 0;
  }

  .tools :global([aria-disabled='true']) {
    background: transparent;
    opacity: 0.38;
    cursor: not-allowed;
  }
</style>
