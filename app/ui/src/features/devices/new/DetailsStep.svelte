<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Chip from '../../../lib/components/Chip.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { MarketplacePlugin } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import {
    COMBINED_TRANSPORTS,
    draftErrors,
    pluginDefaults,
    pluginTypeName,
    togglePlugin,
    type CombinedTransport,
    type DeviceDraft,
  } from './draft';
  import type { PluginTypes } from './plugin-types.svelte';
  import PluginSettings from './PluginSettings.svelte';

  /**
   * Name, manufacturer and model (docs/UI_INVENTORY.md 7.1.01); a Combined device's transports
   * and plugins (7.1.02), a plugin not installed being installed first (7.1.03); the settings of
   * each plugin, with its pairing (7.1.04).
   */
  interface Props {
    http: HubHttpClient;
    draft: DeviceDraft;
    plugins: PluginTypes;
    /** Shows what is missing, once the user tried to go on. */
    showErrors: boolean;
    canInstall: boolean;
    installing: string | null;
    onoffer: (entry: MarketplacePlugin) => void;
  }

  let {
    http,
    draft = $bindable(),
    plugins,
    showErrors,
    canInstall,
    installing,
    onoffer,
  }: Props = $props();

  const TRANSPORT_LABELS: Record<CombinedTransport, MessageKey> = {
    ir: 'device_new.kind_ir',
    bt: 'device_new.kind_bt',
    http: 'device_new.kind_http',
    tcp: 'device_new.kind_tcp',
    mqtt: 'device_new.kind_mqtt',
    plugin: 'device_new.transport_plugin',
  };

  const errors = $derived(showErrors ? draftErrors(draft) : {});
  const error = (key: MessageKey | undefined) => (key ? t(key) : undefined);
  const combined = $derived(draft.kind === 'Combined');
  const withPlugins = $derived(
    draft.kind === 'plugin' || (combined && draft.transports.includes('plugin')),
  );
  // A plugin device takes its plugin's maker and type when they are left empty.
  const devicePlugin = $derived(
    draft.kind === 'plugin' ? plugins.find(draft.plugins[0] ?? '') : undefined,
  );
  const defaults = $derived(devicePlugin ? pluginDefaults(devicePlugin) : null);

  function toggleTransport(transport: CombinedTransport, on: boolean): void {
    draft.transports = on
      ? [...draft.transports, transport]
      : draft.transports.filter((ticked) => ticked !== transport);
  }
</script>

<div class="details">
  <TextField
    label={t('device_new.name')}
    bind:value={draft.name}
    autocomplete="off"
    error={error(errors.name)}
  />
  <TextField
    label={t('device_new.manufacturer')}
    bind:value={draft.manufacturer}
    autocomplete="off"
    placeholder={defaults?.manufacturer}
    hint={defaults ? t('device_new.plugin_default_hint') : undefined}
    error={error(errors.manufacturer)}
  />
  <TextField
    label={t('device_new.model')}
    bind:value={draft.model}
    autocomplete="off"
    placeholder={defaults?.model}
    error={error(errors.model)}
  />

  {#if combined}
    <section class="section">
      <SectionLabel id="transports-label" label={t('device_new.transports')} level={3} />
      <p class="note">{t('device_new.transports_help')}</p>
      <div class="chips" role="group" aria-labelledby="transports-label">
        {#each COMBINED_TRANSPORTS as transport (transport)}
          <Chip
            variant="filter"
            label={t(TRANSPORT_LABELS[transport])}
            selected={draft.transports.includes(transport)}
            onchange={(on) => toggleTransport(transport, on)}
          />
        {/each}
      </div>
      {#if errors.transports}<p class="error" role="alert">{t(errors.transports)}</p>{/if}
    </section>
  {/if}

  {#if combined && draft.transports.includes('plugin')}
    <section class="section">
      <SectionLabel id="combined-plugins-label" label={t('device_new.plugins')} level={3} />
      <div class="chips" role="group" aria-labelledby="combined-plugins-label">
        {#each plugins.types as type (type.id)}
          <Chip
            variant="filter"
            label={pluginTypeName(type)}
            selected={draft.plugins.includes(type.id)}
            onchange={(on) => togglePlugin(draft, type, on)}
          />
        {/each}
      </div>
      {#if plugins.offers.length > 0}
        <!-- Buttons, not chips: a declined install leaves nothing ticked. -->
        <div class="chips">
          {#each plugins.offers as entry (entry.id)}
            <Button
              variant="outlined"
              size="small"
              disabled={!canInstall || installing !== null}
              loading={installing === entry.id}
              onclick={() => onoffer(entry)}
            >
              {t('device_new.install_chip', {
                name: entry.device_definition?.display_name || entry.name || entry.id,
              })}
            </Button>
          {/each}
        </div>
      {/if}
      {#if plugins.catalog === null}
        <div>
          <Button
            variant="tonal"
            size="small"
            loading={plugins.catalogLoading}
            onclick={() => void plugins.loadCatalog()}
          >
            {t('device_new.find_plugins')}
          </Button>
        </div>
      {/if}
      {#if plugins.catalogError}
        <p class="note" role="alert">
          {t('plugins.market_failed', { error: errorMessage(plugins.catalogError) })}
        </p>
      {/if}
      {#if errors.plugins}<p class="error" role="alert">{t(errors.plugins)}</p>{/if}
    </section>
  {/if}

  {#if withPlugins}
    {#each draft.plugins as id (id)}
      {@const plugin = plugins.find(id)}
      {#if plugin && draft.config[id]}
        <PluginSettings {http} {plugin} bind:values={draft.config[id]} />
      {/if}
    {/each}
  {/if}
</div>

<style>
  .details {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .section {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .note,
  .error {
    margin: 0;
  }

  .note {
    color: var(--text-variant);
  }

  .error {
    color: var(--error);
  }
</style>
