<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { ActivityStep, Device } from '../../../lib/services/types';
  import type { ActivityDraft } from '../draft';
  import { commandMissing } from '../sequence';
  import type { LiveTest } from './live-test.svelte';
  import SequenceList from './SequenceList.svelte';

  /**
   * The turn-on and turn-off steps (docs/UI_INVENTORY.md 6.07, 6.10): what the Hub sends after
   * it powered the devices on, and before it powers them off. Each can be tried on the devices
   * as it is edited (6.13).
   */
  interface Props {
    draft: ActivityDraft;
    devices: Device[];
    /** Power Off has one sequence, the steps run when everything turns off. */
    powerOff: boolean;
    liveTest: Pick<LiveTest, 'running' | 'waiting' | 'run'>;
  }

  let { draft = $bindable(), devices, powerOff, liveTest }: Props = $props();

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
  {@render test(draft.startSequence)}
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
      {@render test(draft.startSequence)}
    {:else}
      <SequenceList
        label={t('activity_editor.turn_off_steps')}
        bind:steps={draft.stopSequence}
        devices={choices}
      />
      {@render test(draft.stopSequence)}
    {/if}
  </div>
{/if}

{#snippet test(steps: ActivityStep[])}
  {@const incomplete = steps.some(commandMissing)}
  <div class="test">
    <Button
      variant="outlined"
      size="small"
      disabled={steps.length === 0 || incomplete || liveTest.running}
      onclick={() => void liveTest.run(steps)}
    >
      {t(
        liveTest.waiting
          ? 'activity_editor.test_waiting'
          : liveTest.running
            ? 'activity_editor.testing'
            : 'activity_editor.test_live',
      )}
    </Button>
    <p class="help">
      {t(incomplete ? 'activity_editor.test_incomplete' : 'activity_editor.test_help')}
    </p>
  </div>
{/snippet}

<style>
  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin-top: var(--space-4);
  }

  .test {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2) var(--space-3);
  }

  .help {
    margin: 0;
    color: var(--text-variant);
  }
</style>
