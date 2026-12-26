<script lang="ts">
  import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import Button from '../../lib/components/Button.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ItemIcon from '../../lib/components/ItemIcon.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths } from '../../lib/icons/item-icons';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { ActivityControl } from '../../lib/services/activity-control.svelte';
  import type { Activity } from '../../lib/services/types';

  /** Switch activity (docs/UI_DESIGN.md 7.3): the other activities, and turning everything off. */
  interface Props {
    open: boolean;
    control: Pick<ActivityControl, 'activities' | 'currentId' | 'startActivity' | 'powerOff'>;
    devicesLine: (activity: Activity) => string | undefined;
    onclose: () => void;
  }

  let { open, control, devicesLine, onclose }: Props = $props();

  const powerPaths = phosphorPaths(powerIcon);
  const others = $derived(
    (control.activities ?? []).filter((activity) => activity.id !== control.currentId),
  );

  // The sheet's one job is done once the Hub is asked: the remote shows the transition.
  function pick(action: () => Promise<void>): void {
    onclose();
    void action();
  }
</script>

<Sheet {open} title={t('remote.switch_activity')} closeLabel={t('actions.close')} {onclose}>
  <div class="switch">
    {#if others.length > 0}
      <ListGroup label={t('remote.other_activities')}>
        {#each others as activity (activity.id)}
          <ListRow
            title={activity.name}
            subtitle={devicesLine(activity)}
            onclick={() => pick(() => control.startActivity(activity.id))}
          >
            {#snippet leading()}
              <IconTile>
                {#snippet icon()}
                  <ItemIcon icon={activity.icon} paths={activityIconPaths(activity)} />
                {/snippet}
              </IconTile>
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>
    {/if}
    <Button variant="power" onclick={() => pick(() => control.powerOff())}>
      <Icon paths={powerPaths} size={20} />
      <span>{t('remote.turn_everything_off')}</span>
    </Button>
  </div>
</Sheet>

<style>
  .switch {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
</style>
