<script lang="ts">
  import { untrack } from 'svelte';
  import { emptyButtonMap, startableActivities } from './button-map';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import SaveBar from '../../../lib/components/SaveBar.svelte';
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { ScreenProps } from '../../../lib/router/routes';
  import { getActivities } from '../../../lib/services/activities';
  import { appHubHttp, appInventory } from '../../../lib/services/app-hub';
  import {
    copySlot,
    getButtonMap,
    saveButtonMap,
    type SlotCopy,
  } from '../../../lib/services/button-maps';
  import { followConfigChanges } from '../../../lib/services/config-changes.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import type { loadRemoteRenderer } from '../../../lib/services/remote-renderer';
  import {
    getRemoteLayouts,
    layoutKey,
    type RemoteLayouts,
  } from '../../../lib/services/remote-layouts';
  import {
    getRemoteConfig,
    getRfStatus,
    pushRemoteConfig,
    saveRemoteConfig,
  } from '../../../lib/services/rf';
  import {
    isRemote,
    RF_SLOT_COUNT,
    rfActionsLocked,
    rfSlots,
    slotKind,
  } from '../../../lib/services/rf-status';
  import type {
    Activity,
    RemoteSlotConfig,
    RemoteSlotMap,
    RfRemoteConfig,
    RfStatus,
  } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { copyToRemote, type KeyCopy } from '../../remote/key-copy';
  import { activityKeys, readEveryRemote, type PairedRemote } from '../../remote/mapped-keys';
  import { webLayout } from '../../remote/web-layout';
  import { expandedWindow } from '../../remote/wide-window.svelte';
  import { OFF_ID } from './binding-source';
  import CopySlotSheet from './CopySlotSheet.svelte';
  import KeyMap from './KeyMap.svelte';
  import { incompleteNavContexts, withDefaultNavKeys } from './nav-keys';
  import {
    changedSettings,
    navKeysActive,
    readRemoteSettings,
    remoteConfigBody,
    type RemoteSettings as Settings,
  } from './remote-config';
  import { remoteModel } from './remote-drawings';
  import { rememberSlot } from './remote-page';
  import RemoteSettings from './RemoteSettings.svelte';
  import RemoteTabs from './RemoteTabs.svelte';

  /**
   * The Harmony remotes on one page, a tab each (docs/UI_DESIGN.md 7.6): the button map of the
   * slot (docs/UI_INVENTORY.md 11.3, docs/API.md 7.6), what each key does per activity, device or
   * key layer, and the settings of a remote with a screen (11.2). Both are edited on the page and
   * saved to the Hub with the Save bar; the map is then pushed to the remote. What the Hub stored
   * is the only source of truth: a save reads it again, Revert brings it back exactly.
   */
  interface Props extends ScreenProps {
    http?: Pick<HubHttpClient, 'get' | 'post' | 'baseUrl'>;
    hub?: Pick<HubStore, 'rfStatus' | 'configChanged' | 'staleFiles' | 'markFresh'> &
      Partial<Pick<HubStore, 'lastButton' | 'btStatus'>>;
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'follow'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    loadRenderer?: typeof loadRemoteRenderer;
    /** The settings under the keys, from 840 px; keys and settings are two tabs below. */
    expanded?: { readonly current: boolean };
  }

  let {
    params,
    http = appHubHttp,
    hub = getHub(),
    inventory = appInventory(),
    snackbar = appSnackbar(),
    loadRenderer,
    expanded = expandedWindow(),
  }: Props = $props();

  const router = getRouter();
  const slot = $derived(Number(params['slot']));
  const validSlot = $derived(Number.isInteger(slot) && slot >= 1 && slot <= RF_SLOT_COUNT);

  let readStatus = $state<RfStatus | null>(null);
  const status = $derived(hub.rfStatus ?? readStatus);
  const slots = $derived(rfSlots(status));
  const remote = $derived(slots[slot - 1]);
  /** Only a touch remote takes the Hub's configuration over RF. */
  const pushable = $derived(remoteModel(remote) === 'touch');
  /** The Hub serves a settings file to other slots too, a USB dongle's included (rf_api.c). */
  const hasSettings = $derived(remote !== undefined && slotKind(remote) === 'screen');
  /** The address asks for the remote's settings. */
  const atSettings = $derived(router.route?.name === 'remote-settings');
  /** Below 840 px: the tab shown, the address's until another is picked. */
  let view = $derived<'buttons' | 'settings'>(atSettings ? 'settings' : 'buttons');
  const tabbed = $derived(hasSettings && !expanded.current);
  const settingsOnly = $derived(tabbed && view === 'settings');

  let activities = $state<Activity[]>([]);
  /** The activity the map shows: the address's at first, kept when another slot is picked. */
  let activityId = $state(untrack(() => params['activity'] ?? OFF_ID));
  /** The settings file as the Hub stored it, null while it could not be read, and the edits. */
  let config = $state.raw<RfRemoteConfig | null>(null);
  let settings = $state<Settings | null>(null);
  /** The keys and the preview follow the settings as edited. */
  const shownConfig = $derived<RemoteSlotConfig>(
    config && settings ? remoteConfigBody(config, settings, slot) : {},
  );
  /** The map as the Hub stored it, as text: Revert parses it, the page compares the draft to it. */
  let stored = $state<string | null>(null);
  let draft = $state<RemoteSlotMap | null>(null);
  let loadError = $state<string | null>(null);
  let saving = $state(false);
  let busy = $state<'push' | 'copy' | null>(null);
  let copyError = $state<string | null>(null);
  let copying = $state(false);
  let clearing = $state(false);
  /** Each read of the slot: an answer for an older one is dropped. */
  let reads = 0;

  const mapDirty = $derived(draft !== null && stored !== null && JSON.stringify(draft) !== stored);
  const settingsDirty = $derived(
    config !== null &&
      settings !== null &&
      changedSettings(readRemoteSettings(config), settings).length > 0,
  );
  const dirty = $derived(mapDirty || settingsDirty);
  guardUnsavedChanges(() => dirty, { holdsPush: true, saving: () => saving });
  // svelte-ignore state_referenced_locally
  inventory.follow();

  /** One read of the slot: its map, the activities and its settings. */
  interface Read {
    readonly run: number;
    readonly map: RemoteSlotMap;
    readonly activities: Activity[];
    readonly config: RfRemoteConfig | null;
  }

  /** Only the touch remotes have settings; a slot without them still has its map. */
  const readConfig = (from: number) => getRemoteConfig(http, from).catch(() => null);

  async function read(): Promise<Read> {
    const run = ++reads;
    const asked = slot;
    try {
      const [map, list, config] = await Promise.all([
        getButtonMap(http, asked),
        getActivities(http),
        readConfig(asked),
      ]);
      return {
        run,
        map,
        activities: Array.isArray(list?.activities) ? list.activities : [],
        config,
      };
    } catch (error) {
      const reason = errorMessage(error);
      // Unsaved changes stay (the change waits). Otherwise saving would replace the Hub's map
      // with an empty one: the page keeps no map to save.
      if (run === reads && !mapDirty) {
        loadError = reason;
        draft = stored = null;
      }
      throw new Error(reason, { cause: error });
    }
  }

  /** Unsaved settings stay, and so does what was read before when the file cannot be read. */
  function showConfig(answer: RfRemoteConfig | null): void {
    if (!answer || settingsDirty) return;
    config = answer;
    settings = readRemoteSettings(answer);
  }

  async function loadConfig(): Promise<void> {
    const asked = slot;
    const answer = await readConfig(asked);
    if (asked === slot) showConfig(answer);
  }

  function show(answer: Read): void | false {
    if (answer.run !== reads) return false;
    activities = answer.activities;
    // An old link may name a deleted activity: the map opens on Off rather than store keys
    // under that id.
    if (!activities.some(({ id }) => String(id) === activityId)) activityId = OFF_ID;
    showConfig(answer.config);
    stored = JSON.stringify(answer.map);
    draft = answer.map;
    loadError = null;
  }

  const load = async (): Promise<void> => void show(await read());

  // The settings are not served while the RF service is stopped: read them once it runs.
  $effect(() => {
    if (status?.running && untrack(() => draft && hasSettings && !config)) void loadConfig();
  });

  // The shell keeps this page when only the address's activity changes: the map follows it. Before
  // the first read, load() checks it against the activities. A remote's settings are on no activity.
  $effect(() => {
    if (atSettings) return;
    const asked = params['activity'] ?? OFF_ID;
    untrack(() => {
      const known = stored === null || activities.some(({ id }) => String(id) === asked);
      activityId = known ? asked : OFF_ID;
    });
  });

  let copySession = 0;
  // The shell keeps this page when only the slot changes: the next slot starts afresh.
  $effect(() => {
    if (!validSlot) return;
    void slot;
    untrack(() => {
      draft = stored = config = settings = null;
      loadError = null;
      rememberSlot(slot);
      void load().catch(() => undefined);
      if (!status)
        void getRfStatus(http).then(
          (answer) => (readStatus = answer),
          () => undefined,
        );
    });
    return () => {
      copySession++;
      copying = false;
      if (busy === 'copy') busy = null;
    };
  });

  // svelte-ignore state_referenced_locally
  const changes = followConfigChanges({
    files: ['remote_map', 'activities'],
    dirty: () => mapDirty,
    read,
    show,
    hub,
  });

  async function saveMap(): Promise<void> {
    const sent = $state.snapshot(draft) as RemoteSlotMap;
    await saveButtonMap(http, slot, sent);
    stored = JSON.stringify(sent);
  }

  async function saveSettings(): Promise<void> {
    const body = remoteConfigBody(config!, settings!, slot);
    await saveRemoteConfig(http, slot, body);
    config = body;
  }

  /** The Hub keeps the map and the settings in two files: one refused leaves the other saved. */
  async function save(): Promise<void> {
    const saves = [
      ...(mapDirty ? [{ run: saveMap, failed: 'remote_map.save_failed' } as const] : []),
      ...(settingsDirty
        ? [{ run: saveSettings, failed: 'remote_settings.save_failed' } as const]
        : []),
    ];
    const saved = t(settingsDirty ? 'remote_settings.saved' : 'remotes.map_saved');
    const failures: string[] = [];
    saving = true;
    try {
      // The map first: the Hub sends the remote its configuration as it stores the settings.
      for (const { run, failed } of saves) {
        try {
          await run();
        } catch (error) {
          failures.push(t(failed, { error: errorMessage(error) }));
        }
      }
      if (failures.length > 0) showFailure(snackbar, failures.join(' '));
      else snackbar.show(saved);
      // The Hub is the source of truth: show what it stored.
      const answer = await read().catch(() => null);
      if (answer && !mapDirty) show(answer);
    } finally {
      saving = false;
    }
  }

  async function push(): Promise<void> {
    busy = 'push';
    try {
      await pushRemoteConfig(http);
      snackbar.show(t('remotes.config_pushed'));
    } catch (error) {
      showFailure(snackbar, t('remote_map.push_failed', { error: errorMessage(error) }));
    } finally {
      busy = null;
    }
  }

  /**
   * Without the touchscreen the remote moves through its screen with its keys only: Off and every
   * activity need all six navigation keys before the map can be saved.
   */
  const touchOff = $derived(shownConfig['touchEnabled'] === false);
  const navMissing = $derived(
    pushable && touchOff && draft ? incompleteNavContexts(draft, activities) : [],
  );
  const contextName = (id: string) =>
    id === OFF_ID
      ? t('remote_map.nav_keys_off')
      : (activities.find((activity) => String(activity.id) === id)?.name ?? id);

  function fillNavDefaults(): void {
    if (draft) draft = navMissing.reduce((map, id) => withDefaultNavKeys(map, id), draft);
  }

  const problem = $derived.by(() => {
    if (mapDirty && navMissing.length > 0) return t('remote_map.nav_keys_problem');
    if (settingsDirty && rfActionsLocked(status)) {
      return t('rf.locked', { slot: status?.ota?.slot ?? '' });
    }
    return undefined;
  });

  const offerSetup = $derived(
    !!remote && isRemote(remote) && !!draft && !mapDirty && !saving && emptyButtonMap(draft),
  );

  // Unpaired slots can hold saved maps. Keep manual copy available in the
  // toolbar, but only suggest it when another remote is paired.
  const suggestCopy = $derived(
    offerSetup && slots.some((other) => other.slot !== slot && isRemote(other)),
  );

  function revert(): void {
    draft = JSON.parse(stored!) as RemoteSlotMap;
    settings = config && readRemoteSettings(config);
  }

  const panelId = (tab: string) => `remote-${tab}`;

  /** The settings come after the keys: their address opens the page on them. */
  function reveal(heading: HTMLElement): void {
    heading.scrollIntoView();
    heading.focus({ preventScroll: true });
  }

  function openCopy(): void {
    if (busy) return;
    copyError = null;
    copying = true;
    if (webActivity) void readWeb();
  }

  /** The activity whose web remote can be copied here; Off has none. */
  const webActivity = $derived(
    startableActivities(activities).find(({ id }) => String(id) === activityId),
  );
  /** What the web remote's keys are found with, read as the sheet opens; null until then. */
  let web = $state.raw<{ layouts: RemoteLayouts['layouts']; remotes: PairedRemote[] } | null>(null);
  let webError = $state<string | null>(null);
  /** Why the web remote's keys cannot be found: a read of the sheet failed, or the devices' did. */
  const webProblem = $derived.by(() => {
    if (webError || inventory.devices || !inventory.error) return webError;
    return t('devices.load_failed', { error: errorMessage(inventory.error) });
  });
  let webReads = 0;

  async function readWeb(): Promise<void> {
    const run = ++webReads;
    web = webError = null;
    try {
      const [{ layouts }, remotes] = await Promise.all([
        getRemoteLayouts(http),
        readEveryRemote(http),
      ]);
      if (run === webReads) web = { layouts, remotes };
    } catch (error) {
      if (run === webReads) {
        webError = t('remote_map.copy_web_failed', { error: errorMessage(error) });
      }
    }
  }

  /** The web remote's keys on this map as edited, which is also the one its keys follow. */
  function webCopy(): KeyCopy<RemoteSlotMap> | null {
    const { devices } = inventory;
    if (!web || !webActivity || !devices || !draft || !remote) return null;
    const target = { slot: remote, map: draft };
    const maps = web.remotes.map((each) => (each.slot.slot === slot ? target.map : each.map));
    const keys = activityKeys(webActivity, devices, maps);
    const layout = webLayout(web.layouts, layoutKey('activity', activityId), keys);
    return copyToRemote(target, activityId, layout, keys);
  }

  function copyWeb(): void {
    const copy = webCopy();
    if (!copy) return;
    draft = copy.result;
    copying = false;
    snackbar.show(t('remote_map.keys_copied', { count: copy.changed.length }));
  }

  async function copy(from: number, what: SlotCopy): Promise<void> {
    if (busy || !copying) return;
    const target = slot;
    const client = http;
    const origin = client.baseUrl;
    const session = ++copySession;
    const current = () =>
      session === copySession && slot === target && client === http && client.baseUrl === origin;
    busy = 'copy';
    copyError = null;
    try {
      if (what.copyMappings) {
        const source = await getButtonMap(client, from);
        if (!current() || !copying || what.targetHasScreen !== pushable) return;
        if (emptyButtonMap(source, !what.targetHasScreen)) {
          copyError = t('remote_map.copy_empty');
          return;
        }
      }
      const reply = await copySlot(client, from, target, what);
      if (!current()) return;
      copying = false;
      const settingsMissing = what.copySettings && reply.copiedSettings === false;
      snackbar.show(
        t(settingsMissing ? 'remote_map.copied_without_settings' : 'remote_map.copied', {
          from,
          to: target,
        }),
      );
      // The Hub wrote this slot's map: the page shows it, dropping the edits the sheet named.
      if (what.copySettings) settings = null;
      await load().catch(() => undefined);
    } catch (error) {
      if (current()) copyError = t('remote_map.copy_failed', { error: errorMessage(error) });
    } finally {
      if (session === copySession) busy = null;
    }
  }
</script>

{#if !validSlot}
  <EmptyState message={t('remote_settings.no_remote', { slot: params['slot'] ?? '' })} />
{:else}
  <div
    class="page"
    role="tabpanel"
    id={panelId(String(slot))}
    aria-labelledby={segmentTabId('remote', String(slot))}
  >
    <div class="toolbar">
      <RemoteTabs
        selected={String(slot)}
        {activityId}
        {status}
        btStatus={hub.btStatus}
        settings={settingsOnly}
        {panelId}
      />
      <div class="actions">
        {#if !suggestCopy}
          <Button
            size="small"
            variant="outlined"
            disabled={!draft || saving || busy !== null}
            onclick={openCopy}
          >
            {t('remote_map.copy_from')}
          </Button>
        {/if}
        <Button
          size="small"
          variant="outlined"
          disabled={!draft || saving}
          onclick={() => (clearing = true)}
        >
          {t('remote_map.clear_map')}
        </Button>
        {#if pushable}
          <Button
            size="small"
            variant="tonal"
            loading={busy === 'push'}
            disabled={dirty || rfActionsLocked(status) || busy !== null}
            onclick={() => void push()}
          >
            {t('remotes.push_config')}
          </Button>
        {/if}
      </div>
    </div>

    {#if status && !slots.some(isRemote)}
      <Banner tone="info" message={t('remote_map.no_remote_paired')} />
    {:else if remote && !remote.active}
      <p class="note">{t('remote_map.slot_empty', { slot })}</p>
    {/if}
    {#if offerSetup}
      <Banner
        tone="warning"
        message={suggestCopy ? t('remote_map.setup_empty') : t('remote_map.setup_here')}
        action={suggestCopy ? { label: t('remote_map.copy_from'), onclick: openCopy } : undefined}
      />
    {/if}
    {#if dirty && pushable}
      <p class="note">{t('remote_map.push_after_save')}</p>
    {/if}
    {#if navMissing.length > 0}
      <Banner
        tone="error"
        message={t('remote_map.nav_keys_required', {
          contexts: navMissing.map(contextName).join(', '),
        })}
        action={{ label: t('remote_map.nav_keys_defaults_all'), onclick: fillNavDefaults }}
      />
    {/if}
    {#if changes.changedElsewhere}
      <Banner
        tone="warning"
        message={t('remote_map.changed_elsewhere')}
        action={{
          label: t('remote_map.reload'),
          onclick: () => void changes.reload().catch(() => undefined),
        }}
      />
    {/if}

    {#if loadError}
      <EmptyState message={t('remote_map.load_failed', { error: loadError })}>
        {#snippet action()}
          <Button onclick={() => void changes.reload().catch(() => undefined)}>
            {t('actions.retry')}
          </Button>
        {/snippet}
      </EmptyState>
    {:else if draft}
      {#if tabbed}
        <SegmentedTabs
          id="remote-view"
          label={t('remotes.edit')}
          segments={[
            { id: 'buttons', label: t('remote_map.view_buttons') },
            { id: 'settings', label: t('nav.settings') },
          ]}
          selected={view}
          onselect={(id) => (view = id as typeof view)}
        />
      {/if}
      <!-- Hidden rather than gone: it keeps the device, layer and key shown. -->
      <div hidden={settingsOnly}>
        <KeyMap
          bind:map={draft}
          {remote}
          config={shownConfig}
          {activities}
          devices={inventory.devices ?? []}
          {http}
          {loadRenderer}
          bind:activityId
          button={hub.lastButton ?? null}
        >
          {#if hasSettings && !tabbed}{@render remoteSettings()}{/if}
        </KeyMap>
      </div>
      {#if settingsOnly}{@render remoteSettings()}{/if}
      <SaveBar
        label={t('remote_map.save')}
        {dirty}
        {saving}
        {problem}
        locked={busy !== null}
        onsave={() => void save()}
      >
        {#snippet secondary(off)}
          <Button variant="text" disabled={off} onclick={revert}>
            {t('remote_map.revert')}
          </Button>
        {/snippet}
      </SaveBar>
    {:else}
      <p class="note">{t('app.loading')}</p>
    {/if}
  </div>
  <!-- The editor's copy only: Save writes it, Revert brings the Hub's map back (#342). -->
  <Dialog
    open={clearing}
    destructive
    title={t('remote_map.clear_map_title', { slot })}
    message={t('remote_map.clear_map_message')}
    confirmLabel={t('remote_map.clear_map')}
    cancelLabel={t('actions.cancel')}
    onconfirm={() => {
      clearing = false;
      // getButtonMap() gives every map its layers: an empty map read back is this one.
      draft = { activities: {}, devices: {}, layers: {} };
    }}
    oncancel={() => (clearing = false)}
  />
  {#if copying}
    <CopySlotSheet
      {slot}
      {slots}
      targetHasScreen={pushable}
      {dirty}
      busy={busy === 'copy'}
      error={copyError}
      keysError={webProblem}
      web={webActivity?.name}
      keyCopy={webCopy}
      onkeys={copyWeb}
      onsubmit={(from, what) => void copy(from, what)}
      onclose={() => (copying = false)}
    />
  {/if}
{/if}

{#snippet remoteSettings()}
  <section class="settings" aria-labelledby="remote-settings">
    <h2 id="remote-settings" tabindex="-1" {@attach atSettings && !tabbed && reveal}>
      {t('screen.remote_settings')}
    </h2>
    {#if status && !status.running}
      <p class="note">{t('rf.service_stopped')}</p>
    {:else if config && settings}
      <RemoteSettings
        remote={remote!}
        bind:edited={settings}
        navLocked={navKeysActive(config)}
        disabled={saving}
        devices={inventory.devices ?? []}
        {http}
        {snackbar}
      />
    {:else}
      <EmptyState message={t('remote_settings.load_failed')}>
        {#snippet action()}
          <Button onclick={() => void loadConfig()}>{t('actions.retry')}</Button>
        {/snippet}
      </EmptyState>
    {/if}
  </section>
{/snippet}

<style>
  .page {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .toolbar {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    justify-content: space-between;
    gap: var(--space-3);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  h2 {
    margin: 0 0 var(--space-3);
    font-size: var(--size-card-title);
    font-weight: 500;
  }

  h2:focus {
    outline: none;
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body-sm, var(--size-caption));
  }
</style>
