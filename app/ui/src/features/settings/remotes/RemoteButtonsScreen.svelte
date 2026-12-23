<script lang="ts">
  import { untrack } from 'svelte';
  import { emptyButtonMap } from './button-map';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import SaveBar from '../../../lib/components/SaveBar.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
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
  import { getRemoteConfig, getRfStatus, pushRemoteConfig } from '../../../lib/services/rf';
  import {
    isRemote,
    RF_SLOT_COUNT,
    rfActionsLocked,
    rfSlots,
  } from '../../../lib/services/rf-status';
  import type {
    Activity,
    RemoteSlotConfig,
    RemoteSlotMap,
    RfStatus,
  } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { OFF_ID } from './binding-source';
  import CopySlotSheet from './CopySlotSheet.svelte';
  import KeyMap from './KeyMap.svelte';
  import { incompleteNavContexts, withDefaultNavKeys } from './nav-keys';
  import { remoteModel } from './remote-drawings';
  import { slotLabel } from './slot-summary';

  /**
   * The button map of one Harmony RF slot (docs/UI_INVENTORY.md 11.3, docs/API.md 7.6): what each
   * key does per activity, device or key layer, edited on the page and saved to the Hub with the
   * Save bar, then pushed to the remote. The Hub's stored map is the only source of truth: a save
   * reads it again, Revert brings it back exactly.
   */
  interface Props extends ScreenProps {
    http?: Pick<HubHttpClient, 'get' | 'post' | 'baseUrl'>;
    hub?: Pick<HubStore, 'rfStatus' | 'configChanged' | 'staleFiles' | 'markFresh'> &
      Partial<Pick<HubStore, 'lastButton'>>;
    inventory?: Pick<InventoryStore, 'devices' | 'follow'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    loadRenderer?: typeof loadRemoteRenderer;
  }

  let {
    params,
    http = appHubHttp,
    hub = getHub(),
    inventory = appInventory(),
    snackbar = appSnackbar(),
    loadRenderer,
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

  let activities = $state<Activity[]>([]);
  /** The activity the map shows: the address's at first, kept when another slot is picked. */
  let activityId = $state(untrack(() => params['activity'] ?? OFF_ID));
  let config = $state<RemoteSlotConfig>({});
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

  const dirty = $derived(draft !== null && stored !== null && JSON.stringify(draft) !== stored);
  guardUnsavedChanges(() => dirty, { holdsPush: true });
  // svelte-ignore state_referenced_locally
  inventory.follow();

  /** One read of the slot: its map, the activities and its settings. */
  interface Read {
    readonly run: number;
    readonly map: RemoteSlotMap;
    readonly activities: Activity[];
    readonly config: RemoteSlotConfig;
  }

  async function read(): Promise<Read> {
    const run = ++reads;
    const asked = slot;
    try {
      const [map, list, settings] = await Promise.all([
        getButtonMap(http, asked),
        getActivities(http),
        // Only the touch remotes have settings; a slot without them still has its map.
        getRemoteConfig(http, asked).catch(() => ({})),
      ]);
      return {
        run,
        map,
        activities: Array.isArray(list?.activities) ? list.activities : [],
        config: settings as RemoteSlotConfig,
      };
    } catch (error) {
      const reason = errorMessage(error);
      // Unsaved changes stay (the change waits). Otherwise saving would replace the Hub's map
      // with an empty one: the page keeps no map to save.
      if (run === reads && !dirty) {
        loadError = reason;
        draft = stored = null;
      }
      throw new Error(reason, { cause: error });
    }
  }

  function show(answer: Read): void | false {
    if (answer.run !== reads) return false;
    activities = answer.activities;
    // An old link may name a deleted activity: the map opens on Off rather than store keys
    // under that id.
    if (!activities.some(({ id }) => String(id) === activityId)) activityId = OFF_ID;
    config = answer.config;
    stored = JSON.stringify(answer.map);
    draft = answer.map;
    loadError = null;
  }

  const load = async (): Promise<void> => void show(await read());

  // The shell keeps this page when only the address's activity changes: the map follows it. Before
  // the first read, load() checks it against the activities.
  $effect(() => {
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
      draft = stored = null;
      loadError = null;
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
    dirty: () => dirty,
    read,
    show,
    hub,
  });

  async function save(): Promise<void> {
    if (!draft) return;
    const sent = $state.snapshot(draft) as RemoteSlotMap;
    saving = true;
    try {
      await saveButtonMap(http, slot, sent);
      stored = JSON.stringify(sent);
      snackbar.show(t('remotes.map_saved'));
      // The Hub is the source of truth: show what it stored.
      await load().catch(() => undefined);
    } catch (error) {
      showFailure(snackbar, t('remote_map.save_failed', { error: errorMessage(error) }));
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
  const touchOff = $derived(config['touchEnabled'] === false || config['touch'] === 0);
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

  const offerSetup = $derived(
    !!remote && isRemote(remote) && !!draft && !dirty && !saving && emptyButtonMap(draft),
  );

  // Unpaired slots can hold saved maps. Keep manual copy available in the
  // toolbar, but only suggest it when another remote is paired.
  const suggestCopy = $derived(
    offerSetup && slots.some((other) => other.slot !== slot && isRemote(other)),
  );

  function openCopy(): void {
    if (busy) return;
    copyError = null;
    copying = true;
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
  <div class="page">
    <div class="toolbar">
      <SelectField
        label={t('remote_map.slot')}
        value={String(slot)}
        options={slots.map((candidate) => ({
          value: String(candidate.slot),
          label: slotLabel(candidate),
        }))}
        onchange={(value) =>
          void router.navigate(
            `/settings/remotes/${value}/buttons${activityId === OFF_ID ? '' : `/${encodeURIComponent(activityId)}`}`,
          )}
      />
      <div class="actions">
        {#if !suggestCopy}
          <Button
            size="small"
            variant="outlined"
            disabled={!draft || saving || busy !== null}
            onclick={openCopy}
          >
            {t('remote_map.copy')}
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
        action={suggestCopy ? { label: t('remote_map.copy'), onclick: openCopy } : undefined}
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
      <KeyMap
        bind:map={draft}
        {remote}
        {config}
        {activities}
        devices={inventory.devices ?? []}
        {http}
        {loadRenderer}
        bind:activityId
        button={hub.lastButton ?? null}
      />
      <SaveBar
        label={t('remote_map.save')}
        {dirty}
        {saving}
        problem={navMissing.length > 0 ? t('remote_map.nav_keys_problem') : undefined}
        locked={busy !== null}
        onsave={() => void save()}
      >
        {#snippet secondary(off)}
          <Button
            variant="text"
            disabled={off}
            onclick={() => (draft = JSON.parse(stored!) as RemoteSlotMap)}
          >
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
      onsubmit={(from, what) => void copy(from, what)}
      onclose={() => (copying = false)}
    />
  {/if}
{/if}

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

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body-sm, var(--size-caption));
  }
</style>
