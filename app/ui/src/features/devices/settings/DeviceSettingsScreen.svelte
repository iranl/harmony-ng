<script lang="ts">
  import { untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import SaveBar from '../../../lib/components/SaveBar.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import IrPortsField from '../IrPortsField.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../../lib/components/snackbar.svelte.js';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { ScreenProps } from '../../../lib/router/routes';
  import { appHubHttp, appInventory } from '../../../lib/services/app-hub';
  import { saveDevice } from '../../../lib/services/devices';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import { getPlugins } from '../../../lib/services/plugins';
  import type { Device, InstalledPlugin } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import InventoryGate from '../InventoryGate.svelte';
  import BluetoothSection from './BluetoothSection.svelte';
  import DeleteDevice from './DeleteDevice.svelte';
  import DetailsSection from './DetailsSection.svelte';
  import {
    anyRemoteSendsIr,
    CONTROL_PORTS,
    DELAY_MS,
    deviceForm,
    deviceKinds,
    formChanges,
    formProblem,
    PRESS_REPEATS,
    type DeviceForm,
  } from './device-form';
  import { hasStepRules } from '../../activities/step-rules';
  import PluginSettingsSection from './PluginSettingsSection.svelte';
  import PowerSection from './PowerSection.svelte';
  import StateSection from './StateSection.svelte';
  import InputsSection from './InputsSection.svelte';
  import { hubInputError } from './device-inputs';

  /**
   * A device's settings (docs/UI_DESIGN.md 7.5 and 10.2, docs/UI_INVENTORY.md 7.2), for
   * administrators: a list page saved with the Save bar, which sends only what changed and shows
   * what the Hub stored after. Bluetooth host actions, the conversion to a combined device and
   * the deletion act at once.
   */
  interface Props extends ScreenProps {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow' | 'device'>;
    hub?: Pick<HubStore, 'btStatus'> & Partial<Pick<HubStore, 'snapshot' | 'rfStatus'>>;
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    params,
    inventory = appInventory(),
    hub = getHub(),
    http = appHubHttp,
    snackbar = appSnackbar(),
  }: Props = $props();

  const router = getRouter();
  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();

  const id = $derived(params['id'] ?? '');
  const device = $derived(inventory.device(id));

  /** The device as the form was read from it; a save sends what differs from it. */
  let base = $state.raw<Device | null>(null);
  let form = $state<DeviceForm | null>(null);
  let saving = $state(false);
  let converting = $state(false);
  let changedElsewhere = $state(false);
  let plugins = $state.raw<InstalledPlugin[]>([]);
  /** The Hub's refusal of the inputs saved, shown while the rows stay as they were sent. */
  let inputsRefusal = $state.raw<{ row?: number; text: string; rows: string } | null>(null);
  let pluginReads = 0;

  const kinds = $derived(base && deviceKinds(base));
  const changes = $derived(base && form ? formChanges(base, form) : {});
  const dirty = $derived(Object.keys(changes).length > 0);
  const problem = $derived(base && form ? formProblem(base, form) : null);
  // A push to the remotes carries this device's settings: it waits for them to be saved.
  guardUnsavedChanges(() => dirty, { holdsPush: true, saving: () => saving });

  function show(next: Device): void {
    base = next;
    form = deviceForm(next);
    changedElsewhere = false;
  }

  // The Hub's list is read again when it changes (another client, a host link made here). A form
  // without changes shows the new values. One with changes keeps them, and says so when any
  // setting the page shows changed meanwhile; a change to nothing it shows (a command learnt) is
  // taken in silently. A save still sends only what was changed here.
  $effect(() => {
    const next = device;
    untrack(() => {
      if (!next || saving || next === base) return;
      if (!base || base.id !== next.id || !dirty) show(next);
      else if (JSON.stringify(deviceForm(next)) === JSON.stringify(deviceForm(base))) base = next;
      else changedElsewhere = true;
    });
  });

  // The plugins' setting fields and names, for a plugin device or a combined one.
  $effect(() => {
    if (!base || !(base.plugin || base.type === 'Combined')) return;
    const run = ++pluginReads;
    untrack(() =>
      getPlugins(http).then(
        (list) => {
          if (run === pluginReads) plugins = list.plugins.filter((each) => each.device_definition);
        },
        () => undefined,
      ),
    );
  });

  async function save(): Promise<void> {
    if (!base || !dirty || problem) return;
    saving = true;
    try {
      await saveDevice(http, base.id, changes);
    } catch (error) {
      saving = false;
      // A list the Hub refused (400, docs/API.md 3.2): on the row it names, nothing was saved.
      const refusal = form && hubInputError(errorMessage(error), form.inputs);
      if (refusal && form) inputsRefusal = { ...refusal, rows: JSON.stringify(form.inputs) };
      showFailure(snackbar, t('device_settings.save_failed', { error: errorMessage(error) }));
      return;
    }
    inputsRefusal = null;
    snackbar.show(t('device_settings.saved'));
    // The Hub is the source of truth: the form shows what it stored. A failed read leaves the
    // list as it was before the save: the form keeps what was saved, now the device's own, so the
    // next read takes the stored device in silently.
    const sent = changes;
    await inventory.load();
    saving = false;
    const stored = inventory.device(id);
    if (stored && !inventory.error) show(stored);
    else if (base) base = { ...base, ...sent } as Device;
  }

  async function convert(): Promise<void> {
    converting = false;
    if (!base) return;
    try {
      await saveDevice(http, base.id, { type: 'Combined' });
      snackbar.show(t('device_settings.converted', { name: base.name }));
    } catch (error) {
      showFailure(snackbar, t('device_settings.save_failed', { error: errorMessage(error) }));
    }
    await inventory.load();
  }

  function deleted(): void {
    // Nothing is left to save: leaving asks nothing. The list it goes back to is read again.
    base = form = null;
    void inventory.load();
    void router.navigate('/devices', { replace: true });
  }

  const portOptions = $derived(
    CONTROL_PORTS.map((port) => ({
      value: String(port),
      label: t(`device_settings.port_${port}`),
    })),
  );
</script>

<InventoryGate {inventory}>
  {#if !device}
    <EmptyState message={t('devices.not_found')} />
  {:else if base && form && kinds}
    {#if changedElsewhere}
      <Banner
        tone="warning"
        message={t('device_settings.changed_elsewhere')}
        action={{ label: t('device_settings.reload'), onclick: () => show(device) }}
      />
    {/if}
    <!-- Off while saving: the save reads the device again, which would replace new edits. -->
    <fieldset class="page" disabled={saving}>
      <DetailsSection
        device={base}
        {kinds}
        bind:form
        {plugins}
        {dirty}
        onconvert={() => (converting = true)}
      />

      <PowerSection
        device={base}
        bind:form
        inventory={inventory.devices ?? []}
        rules={hasStepRules(hub)}
      />

      <section aria-labelledby="ds-timing">
        <SectionLabel label={t('device_settings.timing')} id="ds-timing" />
        <p class="help">{t('device_settings.timing_help')}</p>
        <ListGroup labelledby="ds-timing">
          {@render delay('interDeviceDelay', 'inter_device')}
          {@render delay('interKeyDelay', 'inter_key')}
          {#if !kinds.ha}{@render delay('holdInterKeyDelay', 'hold_inter_key')}{/if}
          {#if kinds.ir}
            <li class="field">
              <Stepper
                label={t('device_settings.press_repeats')}
                hint={t('device_settings.press_repeats_hint')}
                decrementLabel={t('device_settings.less')}
                incrementLabel={t('device_settings.more')}
                min={PRESS_REPEATS.min}
                max={PRESS_REPEATS.max}
                bind:value={form.pressMinRepeats}
              />
            </li>
            <li>
              <SwitchRow
                label={t('device_settings.repeat_per_hold')}
                description={t('device_settings.repeat_per_hold_detail')}
                bind:checked={form.repeatPerHold}
              />
            </li>
          {/if}
        </ListGroup>
      </section>

      <StateSection device={base} {kinds} bind:form />
      <InputsSection
        device={base}
        {kinds}
        bind:form
        refusal={inputsRefusal?.rows === JSON.stringify(form.inputs) ? inputsRefusal : null}
      />

      <section aria-labelledby="ds-visibility">
        <SectionLabel label={t('device_settings.visibility')} id="ds-visibility" />
        <ListGroup labelledby="ds-visibility">
          <li>
            <SwitchRow
              label={t('device_settings.hide_on_remote')}
              description={t('device_settings.hide_on_remote_detail')}
              bind:checked={form.hideOnRemote}
            />
          </li>
          <li>
            <SwitchRow
              label={t('device_settings.hide_in_devices')}
              description={t('device_settings.hide_in_devices_detail')}
              bind:checked={form.hideInDevicesTab}
            />
          </li>
          {#if kinds.ir}
            <li class="field">
              <IrPortsField
                label={t('device_settings.port')}
                hint={t('device_settings.port_hint')}
                outputs={hub.snapshot?.hub.ir_outputs ?? 3}
                options={portOptions}
                remote={anyRemoteSendsIr(hub.rfStatus?.slots)}
                value={form.controlPort}
                onchange={(value) => form && (form.controlPort = value)}
              />
            </li>
          {/if}
        </ListGroup>
      </section>

      {#if kinds.bluetooth}
        <BluetoothSection
          device={base}
          devices={inventory.devices ?? []}
          bind:form
          {http}
          {hub}
          {inventory}
          {snackbar}
        />
      {/if}

      {#each form.plugins as pluginId (pluginId)}
        <PluginSettingsSection
          {pluginId}
          plugin={plugins.find((each) => each.id === pluginId)}
          config={form.pluginConfigs[pluginId] ?? {}}
          onchange={(config) => form && (form.pluginConfigs[pluginId] = config)}
        />
      {/each}

      <DeleteDevice device={base} {http} {snackbar} ondeleted={deleted} />
    </fieldset>

    <SaveBar
      label={t('actions.save')}
      {dirty}
      {saving}
      problem={problem ? t(problem) : undefined}
      onsave={() => void save()}
    />
  {/if}
</InventoryGate>

{#snippet delay(
  field: 'interDeviceDelay' | 'interKeyDelay' | 'holdInterKeyDelay',
  key: 'inter_device' | 'inter_key' | 'hold_inter_key',
)}
  {#if form}
    <li class="field">
      <Stepper
        label={t(`device_settings.${key}`)}
        hint={t(`device_settings.${key}_hint`)}
        decrementLabel={t('device_settings.less')}
        incrementLabel={t('device_settings.more')}
        min={DELAY_MS.min}
        max={DELAY_MS.max}
        step={10}
        bind:value={form[field]}
      />
    </li>
  {/if}
{/snippet}

<Dialog
  open={converting}
  destructive
  title={t('device_settings.convert_title', { name: base?.name ?? '' })}
  message={t('device_settings.convert_message')}
  confirmLabel={t('device_settings.convert')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void convert()}
  oncancel={() => (converting = false)}
/>

<style>
  .page {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
    min-inline-size: 0;
    margin: 0;
    padding: 0;
    border: 0;
  }

  li {
    list-style: none;
  }

  li:not(:first-child) {
    border-top: 1px solid var(--divider);
  }

  .field {
    padding: var(--space-2) var(--space-4) var(--space-3);
  }

  .help {
    margin: 0 0 var(--space-2);
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.5;
  }
</style>
