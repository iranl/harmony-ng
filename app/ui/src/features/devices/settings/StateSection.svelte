<script lang="ts">
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import RadioGroup, { type RadioOption } from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { commandOf } from '../../../lib/services/devices';
  import type { Device, StateSource } from '../../../lib/services/types';
  import type { DeviceForm, DeviceKinds, ProbeKind } from './device-form';

  /**
   * How the Hub knows the device's state (docs/API.md 13, docs/UI_DESIGN.md 7.5) and the inputs
   * activities can pick on it: what the remote's state strip and Fix it read.
   */
  interface Props {
    device: Device;
    kinds: DeviceKinds;
    form: DeviceForm;
  }

  let { device, kinds, form = $bindable() }: Props = $props();

  // Each source needs something of the device (docs/API.md 3.2). Home Assistant can report the
  // state of any device (13.4), such as a host whose Bluetooth link stays up in standby (13.2).
  const sources = $derived<RadioOption[]>([
    { value: 'assumed', label: t('device_settings.state_assumed') },
    {
      value: 'bt_link',
      label: t('device_settings.state_bt_link'),
      description: device.bdaddr ? undefined : t('device_settings.state_bt_link_needs'),
      disabled: !device.bdaddr,
    },
    { value: 'probe', label: t('device_settings.state_probe') },
    {
      value: 'plugin',
      label: t('device_settings.state_plugin'),
      description: device.plugin ? undefined : t('device_settings.state_plugin_needs'),
      disabled: !device.plugin,
    },
    { value: 'ha', label: t('device_settings.state_ha_reports') },
  ]);

  const probeKinds = $derived<RadioOption[]>([
    ...(kinds.network ? [{ value: 'device', label: t('device_settings.probe_device') }] : []),
    { value: 'tcp', label: t('device_settings.probe_tcp') },
    { value: 'url', label: t('device_settings.probe_url') },
  ]);

  /** The commands the Hub treats as input selects (docs/ACTIVITY_FSM_DESIGN.md section 6). */
  const inputs = $derived(
    device.commands
      .map(commandOf)
      .filter((command) => command.class === 'input' || /^input/i.test(command.name))
      .map((command) => command.name),
  );

  function setSource(value: string | number): void {
    form.stateSource = value as StateSource;
    // A device without a connection of its own needs a target of the user's.
    if (form.stateSource === 'probe' && form.probeKind === 'device' && !kinds.network) {
      form.probeKind = 'tcp';
    }
  }
</script>

<section aria-labelledby="ds-state">
  <SectionLabel label={t('device_settings.state')} id="ds-state" />
  {#if kinds.ha}
    <ListGroup labelledby="ds-state">
      <ListRow title={t('device_settings.state_source')} value={t('device_settings.state_ha')} />
    </ListGroup>
  {:else}
    <RadioGroup
      label={t('device_settings.state_source')}
      options={sources}
      value={form.stateSource}
      onchange={setSource}
    />
    {#if form.stateSource === 'probe'}
      <div class="probe">
        <RadioGroup
          label={t('device_settings.probe_target')}
          options={probeKinds}
          value={form.probeKind}
          onchange={(value) => (form.probeKind = value as ProbeKind)}
        />
        {#if form.probeKind === 'tcp'}
          <TextField
            label={t('device_settings.probe_host')}
            autocomplete="off"
            bind:value={form.probeHost}
          />
          <TextField
            label={t('device_settings.probe_port')}
            type="number"
            min={1}
            max={65535}
            value={form.probePort}
            oninput={(event) => (form.probePort = Number(event.currentTarget.value))}
          />
        {:else if form.probeKind === 'url'}
          <TextField
            label={t('device_settings.probe_url_field')}
            hint={t('device_settings.probe_url_hint')}
            type="url"
            autocomplete="off"
            bind:value={form.probeUrl}
          />
        {/if}
      </div>
    {/if}
  {/if}

  <div class="inputs">
    <ListGroup label={t('device_settings.inputs')}>
      <ListRow
        title={t('device_settings.inputs')}
        subtitle={inputs.length ? inputs.join(', ') : t('device_settings.no_inputs')}
        href={`#/devices/${encodeURIComponent(device.id)}/commands`}
        chevron
      />
    </ListGroup>
  </div>
</section>

<style>
  .probe {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin-top: var(--space-4);
  }

  .inputs {
    margin-top: var(--space-4);
  }
</style>
