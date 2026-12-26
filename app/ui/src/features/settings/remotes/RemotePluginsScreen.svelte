<script lang="ts">
  import { onDestroy, onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../../lib/components/snackbar.svelte.js';
  import { formatNumber, t } from '../../../lib/i18n/index.svelte';
  import type { ScreenProps } from '../../../lib/router/routes';
  import { appHubHttp, appSession } from '../../../lib/services/app-hub';
  import type { HubHttpClient } from '../../../lib/services/http';
  import {
    REMOTE_PLUGIN_MAX_BYTES,
    getRemoteCatalog,
    getRemotePluginProgress,
    getRemotePlugins,
    installRemoteArchive,
    installRemoteCatalogEntry,
    launchRemoteApp,
    progressPercent,
    remotePluginRoomKb,
    remotePluginTooLarge,
    removeRemotePlugin,
    setRemoteTheme,
    stopRemoteApp,
    type RemoteCatalogEntry,
    type RemoteInstallReply,
    type RemotePluginProgress,
    type RemotePluginType,
    type RemotePluginsState,
    type ThemeSlot,
  } from '../../../lib/services/remote-plugins';
  import { RF_SLOT_COUNT } from '../../../lib/services/rf-status';
  import type { SessionStore } from '../../../lib/services/session.svelte';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Settings, Remotes, a remote, Themes and apps (docs/REMOTE_PLUGINS.md): what the Hub installed
   * on a Linux 6.18 screen remote, the marketplace, a package from a file and the radio transfer.
   */
  interface Props extends ScreenProps {
    http?: HubHttpClient;
    session?: Pick<SessionStore, 'status'>;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    params,
    http = appHubHttp,
    session = appSession(),
    snackbar = appSnackbar(),
  }: Props = $props();

  const slot = $derived(Number(params['slot']));
  const validSlot = $derived(Number.isInteger(slot) && slot >= 1 && slot <= RF_SLOT_COUNT);

  const tabsId = 'remote-plugin-tabs';
  const panelId = (id: string) => `${tabsId}-panel-${id}`;
  let tab = $state<RemotePluginType>('theme');

  let info = $state.raw<RemotePluginsState | null>(null);
  let loadFailed = $state(false);
  let catalog = $state.raw<RemoteCatalogEntry[] | null>(null);
  let catalogError = $state('');
  let catalogLoading = $state(false);
  let progress = $state.raw<RemotePluginProgress | null>(null);
  let busy = $state<string | null>(null);
  let removing = $state<{ id: string; name: string } | null>(null);
  let accepting = $state<{
    reply: Extract<RemoteInstallReply, { ok: false }>;
    retry: () => Promise<RemoteInstallReply>;
  } | null>(null);
  let fileInput = $state<HTMLInputElement>();
  let poll: ReturnType<typeof setTimeout> | undefined;
  let destroyed = false;

  // The Hub refuses apps while sign-in is off: an app reaches the Hub through its permissions.
  const appsLocked = $derived(session.status === 'open');
  const installed = $derived((info?.installed ?? []).filter((p) => p.type === tab));
  const live = $derived(new Map((info?.on_remote ?? []).map((p) => [p.id, p])));
  const offered = $derived((catalog ?? []).filter((e) => e.type === tab));
  const roomKb = $derived(remotePluginRoomKb(info?.space));
  const megabytes = (kb: number) => formatNumber(kb / 1024, { maximumFractionDigits: 1 });
  const transferring = $derived(
    progress !== null && ['preparing', 'sending', 'installing'].includes(progress.state),
  );

  async function load(liveList = true): Promise<void> {
    if (!validSlot) return;
    try {
      info = await getRemotePlugins(http, slot, liveList);
      loadFailed = false;
    } catch {
      loadFailed = true;
    }
  }

  async function loadCatalog(refresh = false): Promise<void> {
    catalogLoading = true;
    try {
      const reply = await getRemoteCatalog(http, refresh);
      catalog = reply.plugins;
      catalogError = reply.error && !reply.plugins.length ? reply.error : '';
    } catch (error) {
      catalogError = errorMessage(error);
    } finally {
      catalogLoading = false;
    }
  }

  function follow(): void {
    clearTimeout(poll);
    if (destroyed) return; // left while a poll was on its way
    poll = setTimeout(async () => {
      try {
        progress = await getRemotePluginProgress(http);
      } catch {
        // one missed poll: the next one tells
      }
      const result = progress?.result;
      if (result && result.state !== 'running') {
        if (result.state === 'done') {
          snackbar.show(t('remote_plugins.installed_ok', { name: result.name || result.id }));
        } else {
          showFailure(snackbar, t('remote_plugins.install_failed', { error: result.error ?? '' }));
        }
        progress = null;
        if (!destroyed) void load();
        return;
      }
      follow();
    }, 1000);
  }

  async function startInstall(
    run: (accept: boolean) => Promise<RemoteInstallReply>,
  ): Promise<void> {
    busy = 'install';
    try {
      const reply = await run(false);
      if (!reply.ok && reply.status === 'needs_acceptance') {
        accepting = { reply, retry: () => run(true) };
        return;
      }
      progress = { ok: true, state: 'preparing' };
      follow();
    } catch (error) {
      showFailure(snackbar, t('remote_plugins.install_failed', { error: errorMessage(error) }));
    } finally {
      busy = null;
    }
  }

  async function accept(): Promise<void> {
    const pending = accepting;
    accepting = null;
    if (!pending) return;
    await startInstall(() => pending.retry());
  }

  async function pickFile(event: Event): Promise<void> {
    const input = event.currentTarget as HTMLInputElement;
    const file = input.files?.[0];
    input.value = '';
    if (!file) return;
    if (file.size > REMOTE_PLUGIN_MAX_BYTES) {
      showFailure(snackbar, t('remote_plugins.install_failed', { error: '> 1 MB' }));
      return;
    }
    if (remotePluginTooLarge(info?.space, file.size)) {
      showFailure(
        snackbar,
        t('remote_plugins.install_failed', { error: t('remote_plugins.no_room') }),
      );
      return;
    }
    const bytes = new Uint8Array(await file.arrayBuffer());
    await startInstall((ok) => installRemoteArchive(http, slot, bytes, ok));
  }

  async function act(key: string, run: () => Promise<unknown>): Promise<void> {
    busy = key;
    try {
      await run();
      await load();
    } catch (error) {
      showFailure(snackbar, errorMessage(error) || t('remote_plugins.no_answer'));
    } finally {
      busy = null;
    }
  }

  const useTheme = (id: string, which: ThemeSlot) =>
    act(`${id}:${which}`, () => setRemoteTheme(http, slot, id, which));

  async function confirmRemove(): Promise<void> {
    const target = removing;
    removing = null;
    if (target) await act(`${target.id}:remove`, () => removeRemotePlugin(http, slot, target.id));
  }

  function themeState(id: string): string {
    const p = live.get(id);
    if (!p) return '';
    return [
      p.active && t('remote_plugins.in_use'),
      p.day && t('remote_plugins.day'),
      p.night && t('remote_plugins.night'),
    ]
      .filter(Boolean)
      .join(' · ');
  }

  onMount(async () => {
    await load();
    try {
      const p = await getRemotePluginProgress(http);
      if (p.slot === slot && ['preparing', 'sending', 'installing'].includes(p.state)) {
        progress = p;
        follow();
      }
    } catch {
      // the screen works without it
    }
  });
  onDestroy(() => {
    destroyed = true;
    clearTimeout(poll);
  });
</script>

{#if !validSlot}
  <EmptyState message={t('remote_settings.no_remote', { slot: params['slot'] ?? '' })} />
{:else if loadFailed}
  <EmptyState message={t('remote_settings.load_failed')}>
    {#snippet action()}
      <Button onclick={() => load()}>{t('actions.retry')}</Button>
    {/snippet}
  </EmptyState>
{:else if !info}
  <Progress label={t('app.loading')} />
{:else if !info.remote.themes}
  <EmptyState message={t('remote_plugins.unsupported')} />
{:else}
  <SegmentedTabs
    id={tabsId}
    label={t('remote_plugins.title')}
    segments={[
      { id: 'theme', label: t('remote_plugins.tab_themes') },
      { id: 'app', label: t('remote_plugins.tab_apps'), disabled: !info.remote.apps },
    ]}
    selected={tab}
    onselect={(id) => (tab = id as RemotePluginType)}
    {panelId}
  />

  <div class="panel" id={panelId(tab)} role="tabpanel" aria-labelledby={segmentTabId(tabsId, tab)}>
    {#if transferring && progress}
      <div class="transfer" aria-live="polite">
        {#if progress.state === 'installing'}
          <p>{t('remote_plugins.checking')}</p>
          <Progress label={t('remote_plugins.checking')} />
        {:else}
          <p>{t('remote_plugins.sending', { percent: progressPercent(progress) })}</p>
          <Progress
            label={t('remote_plugins.sending', { percent: progressPercent(progress) })}
            variant="stepped"
            value={progressPercent(progress)}
            max={100}
          />
        {/if}
      </div>
    {/if}

    {#if tab === 'app' && appsLocked}
      <Banner tone="warning" message={t('remote_plugins.apps_need_auth')} />
    {/if}

    <SectionLabel label={t('remote_plugins.installed')} id="rp-installed" />
    {#if roomKb !== null}
      <p class="note">{t('remote_plugins.space', { free: megabytes(roomKb) })}</p>
    {/if}
    {#if installed.length === 0}
      <p class="note">{t('remote_plugins.none_installed')}</p>
    {:else}
      <ListGroup labelledby="rp-installed">
        {#each installed as plugin (plugin.id)}
          <ListRow
            title={plugin.name || plugin.id}
            subtitle={[
              t('remote_plugins.version', { version: plugin.version ?? '' }),
              tab === 'theme'
                ? themeState(plugin.id)
                : info.app?.id === plugin.id && info.app.state === 'running'
                  ? t('remote_plugins.running')
                  : '',
            ]
              .filter(Boolean)
              .join(' · ')}
          >
            {#snippet trailing(titleId)}
              <div class="actions">
                {#if tab === 'theme'}
                  <Button
                    context={titleId}
                    size="small"
                    variant="tonal"
                    loading={busy === `${plugin.id}:now`}
                    disabled={busy !== null || transferring}
                    onclick={() => useTheme(plugin.id, 'now')}
                  >
                    {t('remote_plugins.use_now')}
                  </Button>
                  <Button
                    context={titleId}
                    size="small"
                    variant="text"
                    loading={busy === `${plugin.id}:day`}
                    disabled={busy !== null || transferring}
                    onclick={() => useTheme(plugin.id, 'day')}
                  >
                    {t('remote_plugins.use_day')}
                  </Button>
                  <Button
                    context={titleId}
                    size="small"
                    variant="text"
                    loading={busy === `${plugin.id}:night`}
                    disabled={busy !== null || transferring}
                    onclick={() => useTheme(plugin.id, 'night')}
                  >
                    {t('remote_plugins.use_night')}
                  </Button>
                {:else if info?.app?.id === plugin.id && info.app.state === 'running'}
                  <Button
                    context={titleId}
                    size="small"
                    variant="tonal"
                    loading={busy === `${plugin.id}:stop`}
                    disabled={busy !== null}
                    onclick={() => act(`${plugin.id}:stop`, () => stopRemoteApp(http, slot))}
                  >
                    {t('remote_plugins.stop')}
                  </Button>
                {:else}
                  <Button
                    context={titleId}
                    size="small"
                    variant="tonal"
                    loading={busy === `${plugin.id}:launch`}
                    disabled={busy !== null || transferring}
                    onclick={() =>
                      act(`${plugin.id}:launch`, () => launchRemoteApp(http, slot, plugin.id))}
                  >
                    {t('remote_plugins.launch')}
                  </Button>
                {/if}
                <Button
                  context={titleId}
                  size="small"
                  variant="text"
                  disabled={busy !== null || transferring}
                  onclick={() => (removing = { id: plugin.id, name: plugin.name || plugin.id })}
                >
                  {t('remote_plugins.remove')}
                </Button>
              </div>
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>
    {/if}

    <SectionLabel label={t('remote_plugins.marketplace')} id="rp-market" />
    {#if catalog === null}
      <Button variant="tonal" loading={catalogLoading} onclick={() => loadCatalog()}>
        {t('remote_plugins.load_catalog')}
      </Button>
    {:else if catalogError}
      <Banner
        tone="error"
        message={t('remote_plugins.catalog_failed', { error: catalogError })}
        action={{
          label: t('actions.retry'),
          onclick: () => loadCatalog(true),
          busy: catalogLoading,
        }}
      />
    {:else if offered.length === 0}
      <p class="note">{t('remote_plugins.catalog_empty')}</p>
    {:else}
      <ListGroup labelledby="rp-market">
        {#each offered as entry (`${entry.repository}/${entry.id}`)}
          <ListRow
            title={entry.name || entry.id}
            subtitle={[
              entry.description,
              t('remote_plugins.version', { version: entry.version }),
              entry.verified ? '' : t('remote_plugins.unverified'),
              remotePluginTooLarge(info?.space, entry.size) ? t('remote_plugins.no_room') : '',
            ]
              .filter(Boolean)
              .join(' · ')}
          >
            {#snippet trailing(titleId)}
              <Button
                context={titleId}
                size="small"
                variant="tonal"
                loading={busy === 'install'}
                disabled={busy !== null ||
                  transferring ||
                  (tab === 'app' && appsLocked) ||
                  remotePluginTooLarge(info?.space, entry.size)}
                onclick={() =>
                  startInstall((ok) => installRemoteCatalogEntry(http, slot, entry.id, ok))}
              >
                {t('remote_plugins.install')}
              </Button>
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>
    {/if}

    <SectionLabel label={t('remote_plugins.upload')} id="rp-upload" />
    <p class="note">{t('remote_plugins.upload_hint')}</p>
    <input
      bind:this={fileInput}
      class="file"
      type="file"
      accept=".tar.gz,.tgz,application/gzip"
      onchange={pickFile}
    />
    <div>
      <Button
        variant="outlined"
        loading={busy === 'install'}
        disabled={busy !== null || transferring || (tab === 'app' && appsLocked)}
        onclick={() => fileInput?.click()}
      >
        {t('remote_plugins.upload')}
      </Button>
    </div>
  </div>

  <Dialog
    open={removing !== null}
    title={t('remote_plugins.remove')}
    message={t('remote_plugins.remove_confirm', { name: removing?.name ?? '' })}
    destructive
    confirmLabel={t('remote_plugins.remove')}
    cancelLabel={t('actions.cancel')}
    onconfirm={confirmRemove}
    oncancel={() => (removing = null)}
  />

  <Dialog
    open={accepting !== null}
    title={t('remote_plugins.permissions_title', { name: accepting?.reply.id ?? '' })}
    message={accepting?.reply.sensitive.length
      ? t('remote_plugins.permissions_sensitive')
      : undefined}
    confirmLabel={t('remote_plugins.accept')}
    cancelLabel={t('actions.cancel')}
    onconfirm={accept}
    oncancel={() => (accepting = null)}
  >
    <ul class="permissions">
      {#each accepting?.reply.permissions ?? [] as permission (permission)}
        <li class:sensitive={accepting?.reply.sensitive.includes(permission)}>
          <code>{permission}</code>
        </li>
      {/each}
    </ul>
  </Dialog>
{/if}

<style>
  .panel {
    margin-top: var(--space-4);
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .transfer {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: end;
    gap: var(--space-1);
  }

  .note {
    margin: 0;
    color: var(--on-surface-variant);
  }

  .file {
    display: none;
  }

  .permissions {
    margin: var(--space-2) 0 0;
    padding-left: var(--space-4);
  }

  .permissions .sensitive {
    color: var(--error);
    font-weight: 600;
  }
</style>
