<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { pluginPairing } from '../../../lib/services/plugins';
  import type { InstalledPlugin } from '../../../lib/services/types';
  import PairingSheet from '../../settings/plugins/PairingSheet.svelte';
  import PluginConfigFields from '../PluginConfigFields.svelte';
  import { configFields, type ConfigValue } from '../plugin-config';
  import { pluginTypeName } from './draft';

  /**
   * A plugin's settings for the new device (docs/PLUGINS.md, `config_fields`), and its pairing
   * when it pairs with the device (docs/UI_INVENTORY.md 7.1.04): what the pairing learns (an
   * address, a key) fills the settings, which the device is then created with.
   */
  interface Props {
    http: HubHttpClient;
    plugin: InstalledPlugin;
    values: Record<string, ConfigValue>;
  }

  let { http, plugin, values = $bindable() }: Props = $props();

  const pairing = $derived(pluginPairing(plugin));
  const portField = $derived(configFields(plugin).find((field) => field.key === 'port'));
  const id = $props.id();
  let pairingOpen = $state(false);

  function paired(config: Record<string, string | number | boolean>): void {
    for (const [key, value] of Object.entries(config)) {
      values[key] = typeof value === 'boolean' ? value : String(value);
    }
  }
</script>

<section class="card" aria-labelledby={id}>
  <h3 class="title" {id}>{t('device_new.plugin_settings', { name: pluginTypeName(plugin) })}</h3>
  <PluginConfigFields
    fields={configFields(plugin)}
    {values}
    onchange={(key, value) => (values[key] = value)}
  />

  {#if pairing}
    <p class="text">
      {pairing.description || t('device_new.pairing_help', { name: pluginTypeName(plugin) })}
    </p>
    <div>
      <Button variant="tonal" disabled={!plugin.enabled} onclick={() => (pairingOpen = true)}>
        {pairing.button_label || t('plugins.pair')}
      </Button>
    </div>
  {/if}
</section>

{#if pairing}
  <PairingSheet
    {http}
    open={pairingOpen}
    pluginId={plugin.id}
    name={pluginTypeName(plugin)}
    {pairing}
    initialHost={typeof values.host === 'string' ? values.host.trim() : ''}
    initialPort={typeof values.port === 'string' || typeof values.port === 'number'
      ? values.port
      : ''}
    portLabel={portField?.label}
    onpaired={paired}
    onclose={() => (pairingOpen = false)}
  />
{/if}

<style>
  .card {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    padding: var(--space-4);
    border: 1px solid var(--divider);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .title {
    margin: 0;
    font-size: var(--size-body);
    font-weight: 500;
    color: var(--text);
  }

  .text {
    margin: 0;
    color: var(--text-variant);
  }
</style>
