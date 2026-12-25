<script lang="ts">
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { ActivityStep, Device } from '../../../lib/services/types';
  import { replacedPower, type ActivityDraft } from '../draft';
  import { commandMissing, stepKind } from '../sequence';
  import type { LiveTest } from './live-test.svelte';
  import SequenceList from './SequenceList.svelte';
  import { sequenceTexts, type SequenceId } from './steps';

  /**
   * The turn-on and turn-off steps (docs/UI_INVENTORY.md 6.07, 6.10): what the Hub sends after
   * it powered the devices on, and before it powers them off; for Power Off, when everything turns
   * off and when an activity starts from it. A step that switches a device itself replaces the
   * device's own power steps, which a notice says. Each can be tried on the devices as it is edited
   * (6.13).
   */
  interface Props {
    draft: ActivityDraft;
    devices: Device[];
    /** Power Off's sequences run when everything turns off, and when an activity starts. */
    powerOff: boolean;
    liveTest: Pick<LiveTest, 'running' | 'waiting' | 'run'>;
    /** The sequence shown. */
    selected: SequenceId;
    /** Offers when a step is done and what its failure does (capability `fsm`). */
    rules?: boolean;
    /** Offers If steps (capability `step_conditions`). */
    conditions?: boolean;
  }

  let {
    draft = $bindable(),
    devices,
    powerOff,
    liveTest,
    selected = $bindable(),
    rules = false,
    conditions = false,
  }: Props = $props();

  const tabsId = 'sequences';
  const panelId = `${tabsId}-panel`;
  const texts = $derived(sequenceTexts(powerOff));

  const replaced = $derived(replacedPower(draft, selected, devices));

  // The activity's own devices first, in power-on order, then every other one.
  const choices = $derived([
    ...draft.deviceIds.flatMap((id) => devices.filter((device) => device.id === id)),
    ...devices.filter((device) => !draft.deviceIds.includes(device.id)),
  ]);
</script>

<SegmentedTabs
  id={tabsId}
  label={t(powerOff ? 'activity_editor.power_off_steps' : 'activity_editor.sequences')}
  segments={[
    { id: 'start', label: t(texts.start.label) },
    { id: 'stop', label: t(texts.stop.label) },
  ]}
  {selected}
  onselect={(id) => (selected = id as SequenceId)}
  panelId={() => panelId}
/>
<div class="panel" role="tabpanel" id={panelId} aria-labelledby={segmentTabId(tabsId, selected)}>
  <p class="help">{t(texts[selected].help)}</p>
  {#each replaced as device (device.id)}
    <Banner
      message={t(
        selected === 'start' ? 'activity_editor.replaced_on' : 'activity_editor.replaced_off',
        { device: device.name },
      )}
    />
  {/each}
  {#if selected === 'start'}
    <SequenceList
      label={t(texts.start.label)}
      bind:steps={draft.startSequence}
      devices={choices}
      turnsOff={powerOff}
      {rules}
      {conditions}
    />
    {@render test(draft.startSequence)}
  {:else}
    <SequenceList
      label={t(texts.stop.label)}
      bind:steps={draft.stopSequence}
      devices={choices}
      turnsOff={!powerOff}
      {rules}
      {conditions}
    />
    {@render test(draft.stopSequence)}
  {/if}
</div>

{#snippet test(steps: ActivityStep[])}
  {@const incomplete = steps.some(commandMissing)}
  <!-- A test is no switch between activities, so the Hub takes no If step in it (docs/API.md 4.8). -->
  {@const condition = steps.some((step) => stepKind(step) === 'if')}
  <div class="test">
    <Button
      variant="outlined"
      size="small"
      disabled={steps.length === 0 || incomplete || condition || liveTest.running}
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
      {t(
        condition
          ? 'activity_editor.test_condition'
          : incomplete
            ? 'activity_editor.test_incomplete'
            : 'activity_editor.test_help',
      )}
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
