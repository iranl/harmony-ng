<script lang="ts">
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Device } from '../../../lib/services/types';
  import type { ActivityDraft } from '../draft';
  import SequenceList from './SequenceList.svelte';

  /**
   * The turn-on and turn-off steps (docs/UI_INVENTORY.md 6.07, 6.10): what the Hub sends after
   * it powered the devices on, and before it powers them off.
   */
  interface Props {
    draft: ActivityDraft;
    devices: Device[];
    /** Power Off has one sequence, the steps run when everything turns off. */
    powerOff: boolean;
  }

  let { draft = $bindable(), devices, powerOff }: Props = $props();

  const tabsId = 'sequences';
  const panelId = `${tabsId}-panel`;
  let selected = $state<'start' | 'stop'>('start');

  // The activity's own devices first, in power-on order, then every other one.
  const choices = $derived([
    ...draft.deviceIds.flatMap((id) => devices.filter((device) => device.id === id)),
    ...devices.filter((device) => !draft.deviceIds.includes(device.id)),
  ]);
</script>

{#if powerOff}
  <SequenceList
    label={t('activity_editor.power_off_steps')}
    bind:steps={draft.startSequence}
    devices={choices}
  />
{:else}
  <SegmentedTabs
    id={tabsId}
    label={t('activity_editor.sequences')}
    segments={[
      { id: 'start', label: t('activity_editor.turn_on_steps') },
      { id: 'stop', label: t('activity_editor.turn_off_steps') },
    ]}
    {selected}
    onselect={(id) => (selected = id as 'start' | 'stop')}
    panelId={() => panelId}
  />
  <div class="panel" role="tabpanel" id={panelId} aria-labelledby={segmentTabId(tabsId, selected)}>
    <p class="help">
      {t(selected === 'start' ? 'activity_editor.turn_on_help' : 'activity_editor.turn_off_help')}
    </p>
    {#if selected === 'start'}
      <SequenceList
        label={t('activity_editor.turn_on_steps')}
        bind:steps={draft.startSequence}
        devices={choices}
      />
    {:else}
      <SequenceList
        label={t('activity_editor.turn_off_steps')}
        bind:steps={draft.stopSequence}
        devices={choices}
      />
    {/if}
  </div>
{/if}

<style>
  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin-top: var(--space-4);
  }

  .help {
    margin: 0;
    color: var(--text-variant);
  }
</style>
