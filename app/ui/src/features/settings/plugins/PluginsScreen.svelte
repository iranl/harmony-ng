<script lang="ts">
  import puzzleIcon from '@phosphor-icons/core/assets/regular/puzzle-piece.svg?raw';
  import TextField from '../../../lib/components/TextField.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { matchesPlugin } from './library';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { appHubHttp, appSession } from '../../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getPlugins } from '../../../lib/services/plugins';
  import type { SessionStore } from '../../../lib/services/session.svelte';
  import type { InstalledPlugin, PluginStorage } from '../../../lib/services/types';
  import ManualInstall from './ManualInstall.svelte';
  import MarketplacePanel from './MarketplacePanel.svelte';
  import PluginCard from './PluginCard.svelte';
  import RepositoriesPanel from './RepositoriesPanel.svelte';

  /**
   * Settings, Plugins (docs/UI_DESIGN.md 7.6; docs/UI_INVENTORY.md 15): the installed plugins
   * and their lifecycle, the marketplace and the repositories it lists.
   */
  interface Props {
    http?: HubHttpClient;
    hub?: Pick<HubStore, 'resyncCount'>;
    session?: Pick<SessionStore, 'status'>;
  }

  let { http = appHubHttp, hub = getHub(), session = appSession() }: Props = $props();

  type Tab = 'installed' | 'marketplace' | 'repositories';
  const tabsId = 'plugin-tabs';
  const panelId = (id: string) => `${tabsId}-panel-${id}`;
  let tab = $state<Tab>('installed');
  let query = $state('');
  let kind = $state('');
  let compact = $state(false);
  let plugins = $state.raw<InstalledPlugin[] | null>(null);
  const matches = $derived((plugins ?? []).filter((p) => matchesPlugin(p, kind, query)));
  let storage = $state.raw<PluginStorage | null>(null);
  let loadFailed = $state(false);

  // The Hub refuses installs, pulls and repository changes while sign-in is off: a plugin runs
  // as root (docs/PLUGINS.md, Authentication).
  const canInstall = $derived(session.status !== 'open');
  const puzzlePaths = phosphorPaths(puzzleIcon);

  async function load(): Promise<void> {
    try {
      const reply = await getPlugins(http);
      plugins = reply.plugins;
      storage = reply.storage ?? null;
      loadFailed = false;
    } catch {
      loadFailed = true;
    }
  }

  // Read again after a reconnect: the Hub may have restarted, and its plugins with it.
  $effect(() => {
    void hub.resyncCount;
    void load();
  });

  async function installed(): Promise<void> {
    await load();
    tab = 'installed';
  }
</script>

<SegmentedTabs
  id={tabsId}
  label={t('plugins.tabs')}
  segments={[
    { id: 'installed', label: t('plugins.installed') },
    { id: 'marketplace', label: t('plugins.marketplace') },
    { id: 'repositories', label: t('plugins.repositories') },
  ]}
  selected={tab}
  onselect={(id) => (tab = id as Tab)}
  {panelId}
/>

{#if !canInstall && tab !== 'installed'}
  <Banner tone="warning" message={t('plugins.sign_in_needed')} />
{/if}

<div class="panel" role="tabpanel" id={panelId(tab)} aria-labelledby={segmentTabId(tabsId, tab)}>
  {#if tab !== 'repositories'}
    {#if storage}
      <SectionLabel label={t('plugins.storage')} />
      <Progress
        variant="stepped"
        label={t('plugins.storage_use', {
          used: storage.used_formatted,
          total: storage.total_formatted,
        })}
        value={storage.used_bytes}
        max={storage.total_bytes}
      />
      <p class="note">
        {t('plugins.storage_use', { used: storage.used_formatted, total: storage.total_formatted })}
        · {t('plugins.storage_free', { free: storage.free_formatted })}
      </p>
    {/if}

    <div class="filters">
      <TextField label={t('library.search')} type="search" bind:value={query} />
      <SelectField
        label={t('library.kind')}
        bind:value={kind}
        options={[
          { value: '', label: t('library.all') },
          { value: 'device', label: t('library.devices') },
          { value: 'remote', label: t('library.remotes') },
        ]}
      />
      <Button variant="outlined" onclick={() => (compact = !compact)}>
        {t(compact ? 'library.grid' : 'library.list')}
      </Button>
      {#if query || kind}<Button
          variant="tonal"
          onclick={() => {
            kind = '';
            query = '';
          }}
        >
          {t('library.reset')}
        </Button>{/if}
    </div>
  {/if}
  {#if tab === 'installed'}
    <SectionLabel label={t('plugins.installed')} />
    {#if loadFailed}
      <p class="note" role="alert">{t('plugins.load_failed')}</p>
      <Button variant="tonal" onclick={() => void load()}>{t('actions.retry')}</Button>
    {:else if plugins === null}
      <p class="note" role="status">{t('app.loading')}</p>
    {:else if plugins.length === 0}
      <EmptyState message={t('plugins.none')}>
        {#snippet icon()}<Icon paths={puzzlePaths} />{/snippet}
        {#snippet action()}
          <Button variant="tonal" onclick={() => (tab = 'marketplace')}>
            {t('plugins.browse')}
          </Button>
        {/snippet}
      </EmptyState>
    {:else}
      {#if !matches.length}<p role="status">{t('library.none')}</p>{/if}
      <div class="cards" class:compact>
        {#each matches as plugin (plugin.id)}
          <PluginCard {http} {plugin} {canInstall} onchanged={load} />
        {/each}
      </div>
    {/if}

    <ManualInstall {http} {canInstall} oninstalled={load} />
  {:else if tab === 'marketplace'}
    <MarketplacePanel
      {kind}
      {query}
      {compact}
      {http}
      installed={plugins ?? []}
      {canInstall}
      oninstalled={installed}
    />
  {:else}
    <RepositoriesPanel {http} {canInstall} />
  {/if}
</div>

<style>
  .filters {
    display: flex;
    flex-wrap: wrap;
    align-items: end;
    gap: var(--space-2);
  }
  .filters :global(> *) {
    min-width: 0;
    max-width: 100%;
  }
  .cards.compact {
    grid-template-columns: 1fr;
  }

  .panel {
    margin-top: var(--space-4);
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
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
</style>
