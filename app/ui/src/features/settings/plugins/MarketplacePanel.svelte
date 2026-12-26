<script lang="ts">
  import { onMount, type Snippet } from 'svelte';
  import Badge from '../../../lib/components/Badge.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import {
    getMarketplace,
    installFromMarketplace,
    marketplaceOffer,
  } from '../../../lib/services/plugins';
  import type {
    InstalledPlugin,
    MarketplacePlugin,
    PluginStorage,
  } from '../../../lib/services/types';
  import { pluginMatcher } from './library';
  import PluginFrame from './PluginFrame.svelte';
  import { pluginStorageFit } from './fit';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * The marketplace (docs/UI_INVENTORY.md 15.04, 15.05). The Hub downloads the catalog from the
   * internet, so it is read only once this panel is opened (docs/UI_DESIGN.md 16).
   */
  interface Props {
    http: HubHttpClient;
    installed: readonly InstalledPlugin[];
    storage?: PluginStorage | null;
    canInstall: boolean;
    /** The text of the search field in `filters`. */
    query?: string;
    oneColumn?: boolean;
    /** The search and the one-column toggle, shown once there is a catalog to search. */
    filters?: Snippet;
    oninstalled: () => Promise<void>;
  }

  let {
    http,
    installed,
    storage = null,
    canInstall,
    query = '',
    oneColumn = false,
    filters,
    oninstalled,
  }: Props = $props();

  let entries = $state.raw<MarketplacePlugin[] | null>(null);
  const matches = $derived((entries ?? []).filter(pluginMatcher(query)));
  let loading = $state(false);
  let loadError = $state('');
  let installing = $state<string | null>(null);

  async function load(refresh: boolean): Promise<void> {
    loading = true;
    try {
      entries = await getMarketplace(http, refresh);
      loadError = '';
    } catch (error) {
      loadError = errorMessage(error);
    } finally {
      loading = false;
    }
  }

  onMount(() => void load(false));

  async function install(entry: MarketplacePlugin): Promise<void> {
    const name = entry.name ?? entry.id;
    installing = entry.id;
    try {
      const route = await installFromMarketplace(http, entry);
      appSnackbar().show(
        t(route === 'browser' ? 'plugins.installed_browser' : 'plugins.installed_done', { name }),
      );
      await oninstalled();
    } catch (error) {
      appSnackbar().show(t('plugins.install_failed', { error: errorMessage(error) }));
    } finally {
      installing = null;
    }
  }
</script>

<div class="bar">
  <p class="note">{t('plugins.market_note')}</p>
  <Button size="small" variant="tonal" {loading} onclick={() => void load(true)}>
    {t('plugins.refresh')}
  </Button>
</div>

{#if loadError}
  <p class="note" role="alert">{t('plugins.market_failed', { error: loadError })}</p>
{:else if entries === null}
  <p class="note" role="status">{t('plugins.market_loading')}</p>
{:else if entries.length === 0}
  <p class="note">{t('plugins.market_empty')}</p>
{:else}
  {@render filters?.()}
  <p class="note" role="status">{matches.length === 0 ? t('plugins.no_match') : ''}</p>
  <div class="cards" class:one-column={oneColumn}>
    {#each matches as entry (`${entry.repository}/${entry.id}`)}
      {@const offer = marketplaceOffer(
        entry,
        installed.find((plugin) => plugin.id === entry.id),
      )}
      {@const fit =
        offer.kind === 'install' || offer.kind === 'update'
          ? pluginStorageFit(entry, storage, { mode: offer.kind })
          : 'unknown'}
      {@const name = entry.name ?? entry.id}
      <PluginFrame
        {name}
        meta={[
          entry.version ? t('plugins.version', { version: entry.version }) : '',
          entry.author ? t('plugins.by', { author: entry.author }) : '',
        ]
          .filter(Boolean)
          .join(' · ')}
      >
        {#snippet status()}
          {#if fit === 'needs_space'}
            <Badge label={t('plugins.fit_needs_space')} />
          {/if}
        {/snippet}
        {#if entry.description}<p class="text">{entry.description}</p>{/if}
        {#if entry.device_definition}
          <p class="text">
            {t('plugins.supports', {
              type: entry.device_definition.display_name ?? entry.device_definition.device_type,
            })}
          </p>
        {/if}
        {#if entry.verified === false}<p class="meta">{t('plugins.unverified')}</p>{/if}
        {#snippet actions(nameId)}
          {#if offer.kind === 'installed'}
            <Badge label={t('plugins.installed_badge')} />
          {:else if offer.kind === 'incompatible'}
            <Badge label={t('plugins.needs_version', { version: offer.version })} />
            {#if offer.reason}<span class="meta">{offer.reason}</span>{/if}
          {:else if offer.kind === 'update'}
            <!-- Plugins update after the Hub, from the Updates screen (docs/UI_DESIGN.md 10.2). -->
            <Button context={nameId} size="small" variant="text" href="#/settings/updates">
              {t('plugins.update_in_updates', { version: offer.version })}
            </Button>
          {:else if entry.download_url}
            <Button
              context={nameId}
              size="small"
              loading={installing === entry.id}
              disabled={!canInstall || (installing !== null && installing !== entry.id)}
              onclick={() => void install(entry)}
            >
              {t('plugins.install')}
            </Button>
          {/if}
          {#if entry.homepage}
            <a class="link" href={entry.homepage} target="_blank" rel="noopener noreferrer">
              {t('plugins.docs')}
            </a>
          {/if}
        {/snippet}
      </PluginFrame>
    {/each}
  </div>
{/if}

<style>
  .cards.one-column {
    grid-template-columns: 1fr;
  }

  .bar {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
  }

  .cards {
    display: grid;
    gap: var(--space-3);
    grid-template-columns: repeat(auto-fill, minmax(min(100%, 22rem), 1fr));
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  /* Out of the layout while it has no text, so it adds no gap above the cards. */
  .note:empty {
    position: absolute;
  }
</style>
