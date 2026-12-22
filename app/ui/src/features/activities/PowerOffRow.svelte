<script lang="ts">
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import Menu from '../../lib/components/Menu.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { Activity } from '../../lib/services/types';
  import { ROW_ICONS } from './row-icons';
  import { readSequence } from './sequence';

  /**
   * Power Off as a real function (docs/UI_INVENTORY.md 6.05): Turn off stops what runs, and admins
   * edit the steps the Hub runs when everything turns off and when an activity starts from it:
   * with an icon on an expanded window, from the menu elsewhere.
   */
  interface Props {
    /** The stored Power Off entry; none until its steps were saved. */
    entry: Activity | null;
    busy: boolean;
    /** Nothing runs: there is nothing to turn off. */
    idle: boolean;
    canEdit: boolean;
    /** Whether the row has room for its action in place of the menu. */
    expanded: boolean;
    onturnoff: () => void;
    onedit: () => void;
  }

  let { entry, busy, idle, canEdit, expanded, onturnoff, onedit }: Props = $props();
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
        disabled={busy || idle}
        onclick={onturnoff}
      >
        {#snippet icon()}<Icon paths={ROW_ICONS.power} size={20} />{/snippet}
      </IconButton>
      {#if canEdit && expanded}
        <span class="edit">
          <IconButton
            variant="ghost"
            aria-label={t('activities.edit_power_off')}
            title={t('activities.edit_power_off')}
            onclick={onedit}
          >
            {#snippet icon()}<Icon paths={ROW_ICONS.edit} size={20} />{/snippet}
          </IconButton>
        </span>
      {:else if canEdit}
        <Menu
          label={t('activities.more', { name: t('activities.power_off') })}
          items={[{ id: 'edit', label: t('activities.edit_power_off') }]}
          onselect={onedit}
        >
          {#snippet trigger()}<Icon paths={ROW_ICONS.menu} size={20} />{/snippet}
        </Menu>
      {/if}
    {/snippet}
  </ListRow>
</ListGroup>

<style>
  /* Room beside Turn off, as in the rows of the activities (ActivityRow). */
  .edit {
    margin-left: var(--space-5);
  }
</style>
