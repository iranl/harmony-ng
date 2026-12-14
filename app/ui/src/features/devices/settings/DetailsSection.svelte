<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconChoiceGrid from '../../../lib/components/IconChoiceGrid.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { deviceIconPaths } from '../../../lib/icons/item-icons';
  import type { Device, InstalledPlugin } from '../../../lib/services/types';
  import { deviceIconChoices, deviceIconName } from '../device-icons';
  import { transportBadge } from '../devices';
  import { COMBINED_TRANSPORTS, type DeviceForm, type DeviceKinds } from './device-form';

  /**
   * What the device is (docs/UI_INVENTORY.md 7.2.03 to 7.2.05): its name, maker, model and
   * icon, and how the Hub reaches it: the transports of a combined device, or the conversion of
   * another one into a combined device, which keeps its commands.
   */
  interface Props {
    device: Device;
    kinds: DeviceKinds;
    form: DeviceForm;
    /** The installed plugins that add a device type, for a combined device's plugin transport. */
    plugins: readonly InstalledPlugin[];
    /** The form has unsaved changes: the conversion, saved at once, waits for them. */
    dirty: boolean;
    onconvert: () => void;
  }

  let { device, kinds, form = $bindable(), plugins, dirty, onconvert }: Props = $props();

  let choosingIcon = $state(false);

  const TRANSPORT_NAMES: Record<(typeof COMBINED_TRANSPORTS)[number], MessageKey> = {
    ir: 'devices.transport_ir',
    bt: 'devices.transport_bluetooth',
    http: 'device_settings.transport_http',
    tcp: 'device_settings.transport_tcp',
    mqtt: 'devices.transport_mqtt',
    plugin: 'devices.transport_plugin',
  };

  // A plugin the device names stays listed when it is no longer installed.
  const pluginChoices = $derived([
    ...plugins.map((plugin) => ({
      id: plugin.id,
      label: plugin.device_definition?.display_name || plugin.name || plugin.id,
    })),
    ...form.plugins
      .filter((id) => !plugins.some((plugin) => plugin.id === id))
      .map((id) => ({ id, label: id })),
  ]);

  function toggled<T>(list: readonly T[], item: T, on: boolean): T[] {
    return on
      ? [...list.filter((each) => each !== item), item]
      : list.filter((each) => each !== item);
  }
</script>

<section aria-labelledby="ds-details">
  <SectionLabel label={t('device_settings.details')} id="ds-details" />
  {#if kinds.ha}
    <ListGroup labelledby="ds-details">
      <ListRow title={device.name} subtitle={t('device_settings.ha_details')} />
    </ListGroup>
  {:else}
    <div class="fields">
      <TextField label={t('device_settings.name')} autocomplete="off" bind:value={form.name} />
      <TextField
        label={t('device_settings.manufacturer')}
        autocomplete="off"
        bind:value={form.manufacturer}
      />
      <TextField label={t('device_settings.model')} autocomplete="off" bind:value={form.model} />
    </div>
  {/if}

  <div class="group">
    <ListGroup label={t('device_settings.details')}>
      <ListRow
        title={t('device_settings.icon')}
        value={form.icon ? deviceIconName(form.icon) : t('device_settings.icon_from_name')}
        chevron
        onclick={() => (choosingIcon = true)}
      >
        {#snippet leading()}<Icon
            paths={deviceIconPaths({ name: form.name, icon: form.icon })}
          />{/snippet}
      </ListRow>
      <ListRow title={t('device_settings.transport')} value={transportBadge(device)} />
    </ListGroup>
  </div>

  {#if kinds.combined}
    <SectionLabel label={t('device_settings.transports')} id="ds-transports" level={3} />
    <p class="help">{t('device_settings.transports_help')}</p>
    <ListGroup labelledby="ds-transports">
      {#each COMBINED_TRANSPORTS as name (name)}
        <li>
          <SwitchRow
            label={t(TRANSPORT_NAMES[name])}
            checked={form.transports.includes(name)}
            onchange={(on) => (form.transports = toggled(form.transports, name, on))}
          />
        </li>
      {/each}
    </ListGroup>
    {#if form.transports.includes('plugin')}
      <SectionLabel label={t('device_settings.plugins')} id="ds-plugins" level={3} />
      {#if pluginChoices.length === 0}
        <p class="help">{t('device_settings.no_device_plugins')}</p>
      {:else}
        <ListGroup labelledby="ds-plugins">
          {#each pluginChoices as plugin (plugin.id)}
            <li>
              <SwitchRow
                label={plugin.label}
                checked={form.plugins.includes(plugin.id)}
                onchange={(on) => (form.plugins = toggled(form.plugins, plugin.id, on))}
              />
            </li>
          {/each}
        </ListGroup>
      {/if}
    {/if}
  {:else if !kinds.ha}
    <div class="convert">
      <p class="help">{t('device_settings.convert_help')}</p>
      <div>
        <Button variant="outlined" disabled={dirty} onclick={onconvert}>
          {t('device_settings.convert')}
        </Button>
      </div>
      {#if dirty}<p class="help">{t('device_settings.convert_after_save')}</p>{/if}
    </div>
  {/if}
</section>

<Sheet
  open={choosingIcon}
  title={t('device_settings.icon')}
  closeLabel={t('actions.close')}
  onclose={() => (choosingIcon = false)}
>
  <IconChoiceGrid
    label={t('device_settings.icon')}
    choices={deviceIconChoices(device.icon)}
    value={form.icon}
    onchange={(icon) => {
      form.icon = icon;
      choosingIcon = false;
    }}
  />
</Sheet>

<style>
  .fields,
  .convert {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .group,
  .convert {
    margin-top: var(--space-4);
  }

  li {
    list-style: none;
  }

  li:not(:first-child) {
    border-top: 1px solid var(--divider);
  }

  .help {
    margin: 0 0 var(--space-2);
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.5;
  }
</style>
