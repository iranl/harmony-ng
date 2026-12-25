<script lang="ts">
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import MoveButtons from '../../lib/components/MoveButtons.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths } from '../../lib/icons/item-icons';
  import type { Activity, Device } from '../../lib/services/types';
  import { deviceNames } from './list';
  import { ROW_ICONS } from './row-icons';
  import { readSequence } from './sequence';

  /**
   * One activity of the list (docs/UI_INVENTORY.md 6.03, 6.04): its devices and steps, Start or,
   * while it runs, Turn off. For admins the row opens the editor, which has the rest; on a wide
   * window it also has the remote's buttons and the moves, which take the place of Start elsewhere
   * while the list is being reordered.
   */
  interface Props {
    activity: Activity;
    devices: readonly Device[];
    running: boolean;
    /** It runs beside the current activity (docs/API.md 4.4c): Start selects it. */
    beside?: boolean;
    busy: boolean;
    canEdit: boolean;
    /** Whether the row has room for all its buttons. */
    wide: boolean;
    reordering: boolean;
    first: boolean;
    last: boolean;
    onstart: () => void;
    onturnoff: () => void;
    /** Opens the keys of the paired Harmony remote; none without one. */
    onbuttons?: () => void;
    onmove: (delta: -1 | 1) => void;
  }

  let {
    activity,
    devices,
    running,
    beside = false,
    busy,
    canEdit,
    wide,
    reordering,
    first,
    last,
    onstart,
    onturnoff,
    onbuttons,
    onmove,
  }: Props = $props();

  const subtitle = $derived.by(() => {
    const names = deviceNames(activity, devices);
    const steps = t('activities.steps', {
      start: readSequence(activity.startSequence).length,
      stop: readSequence(activity.stopSequence).length,
    });
    return [
      running ? t('activities.running') : beside ? t('activities.running_beside') : null,
      names.length > 0 ? names.join(', ') : t('activities.no_devices'),
      steps,
    ]
      .filter(Boolean)
      .join(' · ');
  });
</script>

<ListRow
  title={activity.name}
  {subtitle}
  href={canEdit ? `#/activities/${encodeURIComponent(activity.id)}/edit` : undefined}
  chevron={canEdit}
>
  {#snippet leading()}
    <IconTile active={running || beside}>
      {#snippet icon()}<Icon paths={activityIconPaths(activity)} />{/snippet}
    </IconTile>
  {/snippet}
  {#snippet trailing()}
    <span class="actions">
      {#if wide || !reordering}
        <span class="run">
          {#if running}
            <IconButton
              aria-label={t('activities.turn_off_name', { name: activity.name })}
              title={t('activities.turn_off_name', { name: activity.name })}
              class="power"
              size={wide ? 'small' : 'default'}
              disabled={busy}
              onclick={onturnoff}
            >
              {#snippet icon()}<Icon paths={ROW_ICONS.power} size={20} />{/snippet}
            </IconButton>
          {:else}
            <IconButton
              aria-label={t('activities.start_name', { name: activity.name })}
              title={t('activities.start_name', { name: activity.name })}
              size={wide ? 'small' : 'default'}
              disabled={busy}
              onclick={onstart}
            >
              {#snippet icon()}<Icon paths={ROW_ICONS.play} size={20} />{/snippet}
            </IconButton>
          {/if}
        </span>
      {/if}
      {#if canEdit && wide && onbuttons}
        <IconButton
          variant="ghost"
          size="small"
          aria-label={t('activities.buttons_name', { name: activity.name })}
          title={t('activities.buttons_name', { name: activity.name })}
          onclick={onbuttons}
        >
          {#snippet icon()}<Icon paths={ROW_ICONS.buttons} size={20} />{/snippet}
        </IconButton>
      {/if}
      {#if canEdit && (wide || reordering)}
        <MoveButtons name={activity.name} {first} {last} {onmove} />
      {/if}
    </span>
  {/snippet}
</ListRow>

<style>
  /* The row opens the editor: a click that just misses the first button does nothing. */
  .actions {
    display: inline-flex;
    align-items: center;
    margin-left: var(--space-2);
  }

  /* Room after Start: a click that misses the next button does not start the activity. */
  .run {
    display: inline-flex;
  }

  .run:not(:last-child) {
    margin-right: var(--space-5);
  }
</style>
