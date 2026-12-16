<script lang="ts">
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { Activity, RfSlot } from '../../lib/services/types';
  import { slotLabel } from '../settings/remotes/slot-summary';

  /** Which paired remote's keys an activity's Buttons entry opens, when there are several. */
  interface Props {
    /** The activity; null while the sheet is closed. */
    activity: Activity | null;
    remotes: readonly RfSlot[];
    onpick: (remote: RfSlot, activity: Activity) => void;
    onclose: () => void;
  }

  let { activity, remotes, onpick, onclose }: Props = $props();
</script>

<Sheet
  open={activity !== null}
  title={t('activities.buttons_remote', { name: activity?.name ?? '' })}
  closeLabel={t('actions.close')}
  {onclose}
>
  <ListGroup>
    {#each remotes as remote (remote.slot)}
      <ListRow title={slotLabel(remote)} onclick={() => activity && onpick(remote, activity)} />
    {/each}
  </ListGroup>
</Sheet>
