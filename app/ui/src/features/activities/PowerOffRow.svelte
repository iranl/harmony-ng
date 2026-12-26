<script lang="ts">
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { POWER_OFF_ID } from '../../lib/services/activities';
  import type { Activity } from '../../lib/services/types';
  import { ROW_ICONS } from './row-icons';
  import { readSequence } from './sequence';

  /**
   * Power Off as a real function (docs/UI_INVENTORY.md 6.05): Turn off stops what runs, and admins
   * open from the row the steps the Hub runs when everything turns off and when an activity starts
   * from it.
   */
  interface Props {
    /** The stored Power Off entry; none until its steps were saved. */
    entry: Activity | null;
    busy: boolean;
    /** Nothing runs: there is nothing to turn off. */
    idle: boolean;
    canEdit: boolean;
    /** Whether the activities' rows show all their buttons, which are then small. */
    wide: boolean;
    onturnoff: () => void;
  }

  let { entry, busy, idle, canEdit, wide, onturnoff }: Props = $props();
</script>

<ListGroup label={t('activities.power_off')}>
  <ListRow
    title={t('activities.power_off')}
    subtitle={entry
      ? t('activities.steps_power_off', {
          off: readSequence(entry.startSequence).length,
          leave: readSequence(entry.stopSequence).length,
        })
      : t('activities.power_off_detail')}
    href={canEdit ? `#/activities/${POWER_OFF_ID}/edit` : undefined}
    chevron={canEdit}
  >
    {#snippet leading()}
      <IconTile>
        {#snippet icon()}<Icon paths={ROW_ICONS.power} />{/snippet}
      </IconTile>
    {/snippet}
    {#snippet trailing()}
      <IconButton
        aria-label={t('activities.turn_off_all')}
        title={t('activities.turn_off_all')}
        class="power"
        size={wide ? 'small' : 'default'}
        disabled={busy || idle}
        onclick={onturnoff}
      >
        {#snippet icon()}<Icon paths={ROW_ICONS.power} size={20} />{/snippet}
      </IconButton>
    {/snippet}
  </ListRow>
</ListGroup>
