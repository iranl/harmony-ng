<script lang="ts">
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Device } from '../../../lib/services/types';
  import SequenceList from '../../activities/editor/SequenceList.svelte';
  import {
    autoPower,
    POWER_ON_DELAY_MS,
    powerModeSteps,
    type DeviceForm,
    type PowerMode,
  } from './device-form';
  import { filledInputs } from './device-inputs';

  /**
   * How the Hub powers the device when an activity starts or ends (docs/UI_INVENTORY.md 7.2.07,
   * 7.2.08): never (kept on), by its discrete commands, by its toggle, or by steps of the
   * user's; and how long it needs to warm up.
   */
  interface Props {
    device: Device;
    form: DeviceForm;
    /**
     * Every device of the Hub: a Combined device's `ha` step takes the value of the Home
     * Assistant command it points at (docs/API.md 12.4).
     */
    inventory?: readonly Device[];
    /** Offers when a step is done and what its failure does (capability `fsm`). */
    rules?: boolean;
  }

  let { device, form = $bindable(), inventory = [], rules = false }: Props = $props();

  // What a step can wait for and what a retry does depend on the settings as a save sends them.
  const edited = $derived<Device>({
    ...device,
    powerOnSequence: form.powerOnSequence,
    powerOffSequence: form.powerOffSequence,
    stateSource: form.stateSource,
    inputs: filledInputs(form.inputs),
  });

  let steps = $state<'on' | 'off'>('on');

  const modes = $derived([
    {
      value: 'auto',
      label: t('device_settings.power_auto'),
      description: t(`device_settings.power_auto_${autoPower(device)}`),
    },
    {
      value: 'discrete',
      label: t('device_settings.power_discrete'),
      description: t('device_settings.power_discrete_detail'),
      disabled: !powerModeSteps(device, 'discrete'),
    },
    {
      value: 'toggle',
      label: t('device_settings.power_toggle'),
      description: t('device_settings.power_toggle_detail'),
      disabled: !powerModeSteps(device, 'toggle'),
    },
    {
      value: 'custom',
      label: t('device_settings.power_custom'),
      description: t('device_settings.power_custom_detail'),
    },
  ]);
</script>

<section aria-labelledby="ds-power">
  <SectionLabel label={t('device_settings.power')} id="ds-power" />
  <ListGroup labelledby="ds-power">
    <li>
      <SwitchRow
        label={t('device_settings.always_on')}
        description={t('device_settings.always_on_detail')}
        bind:checked={form.isPowerAlwaysOn}
      />
    </li>
    <li class="field">
      <Stepper
        label={t('device_settings.power_on_delay')}
        hint={t('device_settings.power_on_delay_hint')}
        min={POWER_ON_DELAY_MS.min}
        max={POWER_ON_DELAY_MS.max}
        step={100}
        disabled={form.isPowerAlwaysOn}
        bind:value={form.powerOnDelay}
      />
    </li>
  </ListGroup>

  {#if !form.isPowerAlwaysOn}
    <div class="modes">
      <RadioGroup
        label={t('device_settings.power_mode')}
        options={modes}
        value={form.powerMode}
        onchange={(value) => (form.powerMode = value as PowerMode)}
      />
    </div>
    {#if form.powerMode === 'custom'}
      <div class="steps">
        <SegmentedTabs
          id="power-steps"
          label={t('device_settings.power_steps')}
          segments={[
            { id: 'on', label: t('device_settings.power_on_steps') },
            { id: 'off', label: t('device_settings.power_off_steps') },
          ]}
          selected={steps}
          onselect={(id) => (steps = id as 'on' | 'off')}
          panelId={() => 'power-steps-panel'}
        />
        <div
          class="panel"
          role="tabpanel"
          id="power-steps-panel"
          aria-labelledby={segmentTabId('power-steps', steps)}
        >
          {#if steps === 'on'}
            <SequenceList
              label={t('device_settings.power_on_steps')}
              bind:steps={form.powerOnSequence}
              devices={[edited]}
              {inventory}
              switched={false}
              {rules}
            />
          {:else}
            <SequenceList
              label={t('device_settings.power_off_steps')}
              bind:steps={form.powerOffSequence}
              devices={[edited]}
              {inventory}
              switched={false}
              turnsOff
              {rules}
            />
          {/if}
        </div>
      </div>
    {/if}
  {/if}
</section>

<style>
  li {
    list-style: none;
  }

  li:not(:first-child) {
    border-top: 1px solid var(--divider);
  }

  .field {
    padding: var(--space-2) var(--space-4);
  }

  .modes,
  .steps {
    margin-top: var(--space-4);
  }

  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin-top: var(--space-4);
  }
</style>
