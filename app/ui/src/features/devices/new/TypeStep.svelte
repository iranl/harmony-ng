<script lang="ts">
  import bluetooth from '@phosphor-icons/core/assets/regular/bluetooth.svg?raw';
  import broadcast from '@phosphor-icons/core/assets/regular/broadcast.svg?raw';
  import files from '@phosphor-icons/core/assets/regular/files.svg?raw';
  import globe from '@phosphor-icons/core/assets/regular/globe.svg?raw';
  import house from '@phosphor-icons/core/assets/regular/house.svg?raw';
  import plugsConnected from '@phosphor-icons/core/assets/regular/plugs-connected.svg?raw';
  import puzzlePiece from '@phosphor-icons/core/assets/regular/puzzle-piece.svg?raw';
  import shareNetwork from '@phosphor-icons/core/assets/regular/share-network.svg?raw';
  import stack from '@phosphor-icons/core/assets/regular/stack.svg?raw';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { HaBridgeStatus } from '../../../lib/services/ha-bridge';
  import type { InstalledPlugin, MarketplacePlugin } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { BASIC_KINDS, pluginTypeName, type DeviceKind } from './draft';
  import type { PluginTypes } from './plugin-types.svelte';

  /**
   * How the Hub controls the new device (docs/UI_INVENTORY.md 7.1.01, 7.1.03, 7.1.05): a type,
   * a plugin's type (one not installed yet is installed first), or a template. Home Assistant
   * devices come from the integration, so its row only says where to pick them.
   */
  interface Props {
    kind: DeviceKind | null;
    /** The plugin of a plugin device. */
    plugin: string | undefined;
    fromTemplate: boolean;
    plugins: PluginTypes;
    haBridge: HaBridgeStatus | null;
    canInstall: boolean;
    /** The plugin being installed. */
    installing: string | null;
    onkind: (kind: Exclude<DeviceKind, 'plugin'>) => void;
    onplugin: (plugin: InstalledPlugin) => void;
    onoffer: (entry: MarketplacePlugin) => void;
    ontemplate: () => void;
  }

  let {
    kind,
    plugin,
    fromTemplate,
    plugins,
    haBridge,
    canInstall,
    installing,
    onkind,
    onplugin,
    onoffer,
    ontemplate,
  }: Props = $props();

  const KINDS: Record<
    (typeof BASIC_KINDS)[number],
    { paths: readonly string[]; title: MessageKey; help: MessageKey }
  > = {
    IR: {
      paths: phosphorPaths(broadcast),
      title: 'device_new.kind_ir',
      help: 'device_new.kind_ir_help',
    },
    BT: {
      paths: phosphorPaths(bluetooth),
      title: 'device_new.kind_bt',
      help: 'device_new.kind_bt_help',
    },
    MQTT: {
      paths: phosphorPaths(shareNetwork),
      title: 'device_new.kind_mqtt',
      help: 'device_new.kind_mqtt_help',
    },
    HTTP: {
      paths: phosphorPaths(globe),
      title: 'device_new.kind_http',
      help: 'device_new.kind_http_help',
    },
    TCP: {
      paths: phosphorPaths(plugsConnected),
      title: 'device_new.kind_tcp',
      help: 'device_new.kind_tcp_help',
    },
    Combined: {
      paths: phosphorPaths(stack),
      title: 'device_new.kind_combined',
      help: 'device_new.kind_combined_help',
    },
  };
  const paths = {
    plugin: phosphorPaths(puzzlePiece),
    template: phosphorPaths(files),
    ha: phosphorPaths(house),
  };
  const chosen = (yes: boolean) => (yes ? t('device_new.chosen') : undefined);
  const showHa = $derived(haBridge !== null && (haBridge.connected || haBridge.devices > 0));
</script>

{#snippet tile(iconPaths: readonly string[])}
  <IconTile>
    {#snippet icon()}<Icon paths={iconPaths} />{/snippet}
  </IconTile>
{/snippet}

<ListGroup label={t('device_new.kinds')}>
  {#each BASIC_KINDS as basic (basic)}
    <ListRow
      title={t(KINDS[basic].title)}
      subtitle={t(KINDS[basic].help)}
      value={chosen(!fromTemplate && kind === basic)}
      chevron
      onclick={() => onkind(basic)}
    >
      {#snippet leading()}{@render tile(KINDS[basic].paths)}{/snippet}
    </ListRow>
  {/each}
</ListGroup>

<section class="section">
  <SectionLabel id="plugin-types-label" label={t('device_new.plugin_types')} />
  {#if plugins.error}
    <Banner
      tone="error"
      message={t('device_new.plugins_failed', { error: errorMessage(plugins.error) })}
      action={{ label: t('actions.retry'), onclick: () => void plugins.load() }}
    />
  {/if}
  {#if plugins.types.length > 0}
    <ListGroup labelledby="plugin-types-label">
      {#each plugins.types as type (type.id)}
        <ListRow
          title={pluginTypeName(type)}
          subtitle={t('device_new.plugin_of', { name: type.name })}
          value={chosen(!fromTemplate && kind === 'plugin' && plugin === type.id)}
          chevron
          onclick={() => onplugin(type)}
        >
          {#snippet leading()}{@render tile(paths.plugin)}{/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {:else if plugins.installed !== null}
    <p class="note">{t('device_new.no_plugin_types')}</p>
  {/if}

  {#if plugins.catalog === null}
    <div>
      <Button
        variant="tonal"
        loading={plugins.catalogLoading}
        onclick={() => void plugins.loadCatalog()}
      >
        {t('device_new.find_plugins')}
      </Button>
    </div>
  {:else if plugins.offers.length > 0}
    {#if !canInstall}<p class="note">{t('plugins.sign_in_needed')}</p>{/if}
    <ListGroup label={t('device_new.offered_types')}>
      {#each plugins.offers as entry (entry.id)}
        <ListRow
          title={entry.device_definition?.display_name || entry.name || entry.id}
          subtitle={t('device_new.offer_of', { name: entry.name ?? entry.id })}
          badge={installing === entry.id ? t('device_new.installing_badge') : t('plugins.install')}
          disabled={!canInstall || installing !== null}
          onclick={() => onoffer(entry)}
        >
          {#snippet leading()}{@render tile(paths.plugin)}{/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {:else}
    <p class="note">{t('device_new.no_offers')}</p>
  {/if}
  {#if plugins.catalogError}
    <p class="note" role="alert">
      {t('plugins.market_failed', { error: errorMessage(plugins.catalogError) })}
    </p>
  {/if}
</section>

<section class="section">
  <SectionLabel id="other-ways-label" label={t('device_new.other_ways')} />
  <ListGroup labelledby="other-ways-label">
    <ListRow
      title={t('device_new.from_template')}
      subtitle={t('device_new.from_template_help')}
      value={chosen(fromTemplate)}
      chevron
      onclick={ontemplate}
    >
      {#snippet leading()}{@render tile(paths.template)}{/snippet}
    </ListRow>
    {#if showHa && haBridge}
      <ListRow
        title={t('devices.transport_ha')}
        subtitle={t('device_new.ha_help', { count: haBridge.devices })}
        href="#/settings/integrations"
        chevron
      >
        {#snippet leading()}{@render tile(paths.ha)}{/snippet}
      </ListRow>
    {/if}
  </ListGroup>
</section>

<style>
  .section {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
  }
</style>
