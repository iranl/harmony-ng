<script lang="ts">
  import { onDestroy, onMount, untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import SaveBar from '../../../lib/components/SaveBar.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { appSnackbar, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import { getActivities, POWER_OFF_ID } from '../../../lib/services/activities';
  import { appHubHttp, appInventory } from '../../../lib/services/app-hub';
  import {
    getBtRemoteMap,
    getBtRemoteStatus,
    pairBtRemote,
    saveBtRemoteMap,
    startBtRemoteScan,
    stopBtRemoteScan,
    unpairBtRemote,
    type BtRemoteHttp,
  } from '../../../lib/services/bt-remote';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import type {
    Activity,
    BtKeyBinding,
    BtRemoteMap,
    BtRemoteStatus,
  } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { BT_REMOTE, LivePress } from '../remotes/live-press.svelte';
  import { BT_KEYS, keyName, type BtKey } from './b25-keys';
  import {
    autoMap,
    bindingActivity,
    bindingDevice,
    bindingKind,
    bindingOf,
    DEFAULT_CONTEXT,
    keyState,
    withBinding,
    withoutAddress,
    withoutBindings,
  } from './b25-map';
  import { pinnedAddress } from './b25-status';
  import B25KeySheet from './B25KeySheet.svelte';
  import B25PairingSection from './B25PairingSection.svelte';
  import BtServiceBanner from '../bluetooth/BtServiceBanner.svelte';
  import B25Picture from './B25Picture.svelte';
  import BtOtherKeys from './BtOtherKeys.svelte';

  /**
   * Settings, Remotes, Bluetooth remote (docs/UI_INVENTORY.md 10): the Homatics B25's status and
   * pairing, and the map of its 38 keys, and of the keys other remotes have, for each activity,
   * edited here and saved as a whole. A key pressed on the remote lights and, when no key's sheet
   * is open, opens its own.
   */
  interface Props {
    http?: BtRemoteHttp;
    /** The Hub's last button event (docs/API.md 10.13). */
    hub?: Partial<Pick<HubStore, 'lastButton'>>;
    inventory?: Pick<InventoryStore, 'devices' | 'follow'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    /** The scan and the pairing are only seen by reading the status again. */
    pollMs?: number;
  }

  let {
    http = appHubHttp,
    hub = getHub(),
    inventory = appInventory(),
    snackbar = appSnackbar(),
    pollMs = 2000,
  }: Props = $props();

  let status = $state.raw<BtRemoteStatus | null>(null);
  /** The map as the Hub stores it, and the editor's copy. */
  let saved = $state.raw<BtRemoteMap | null>(null);
  let draft = $state.raw<BtRemoteMap>({});
  let activities = $state.raw<Activity[]>([]);
  let loadError = $state<string | null>(null);
  let context = $state(DEFAULT_CONTEXT);
  let picked = $state<BtKey | null>(null);
  let note = $state<string | null>(null);
  let saving = $state(false);
  let confirmClear = $state(false);
  let confirmUnpair = $state(false);
  let autoDevice = $state('');
  let timer: ReturnType<typeof setInterval> | undefined;

  const devices = $derived(inventory.devices ?? []);
  const dirty = $derived(saved !== null && JSON.stringify(draft) !== JSON.stringify(saved));
  const pinned = $derived(pinnedAddress(status, saved));
  const remoteName = $derived(status?.name ?? saved?.remote?.name ?? t('bt.ble_remote_model'));

  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();
  guardUnsavedChanges(() => dirty, { saving: () => saving });

  const deviceName = (id: string) =>
    devices.find((device) => device.id === id)?.name ?? t('b25.missing', { id });
  const activityName = (id: string) =>
    id === DEFAULT_CONTEXT
      ? t('b25.context_default')
      : (activities.find((activity) => activity.id === id)?.name ?? t('b25.missing', { id }));

  function actionText(binding: BtKeyBinding | undefined): string | null {
    switch (bindingKind(binding)) {
      case 'unmapped':
        return null;
      case 'device_cmd':
        return t('b25.action_device', {
          command: String(binding?.command ?? ''),
          device: deviceName(bindingDevice(binding) ?? ''),
        });
      case 'activity_start':
        return t('b25.action_start', { activity: activityName(bindingActivity(binding) ?? '') });
      case 'activity_stop':
        return t('terms.turn_off');
      case 'other':
        return t('b25.action_other', { action: String(binding?.action ?? binding?.type) });
    }
  }

  /** A key unmapped in an activity is described by the default it falls back to. */
  function describe(key: BtKey) {
    const state = keyState(draft, context, key.id);
    const from = state === 'inherited' ? DEFAULT_CONTEXT : context;
    return { state, action: actionText(bindingOf(draft, from, key.id)) };
  }

  const live = new LivePress(untrack(() => hub.lastButton ?? null));
  onDestroy(() => live.dispose());
  const keyIds = BT_KEYS.map((key) => key.id);
  /** The last key pressed on the remote, with what it does in the context shown then. */
  let lastPressed = $state('');
  $effect(() => {
    const event = hub.lastButton ?? null;
    untrack(() => {
      const id = live.take(event, BT_REMOTE, keyIds);
      const key = BT_KEYS.find((each) => each.id === id);
      if (!key) return;
      const { action } = describe(key);
      lastPressed = action ? `${keyName(key)}: ${action}` : keyName(key);
      picked ??= key;
    });
  });

  const contextOptions = $derived([
    { value: DEFAULT_CONTEXT, label: t('b25.context_default') },
    ...activities.map((activity) => ({ value: activity.id, label: activity.name })),
  ]);
  const deviceOptions = $derived([
    { value: '', label: t('b25.choose') },
    ...devices.map((device) => ({ value: device.id, label: device.name })),
  ]);

  function fail(error: unknown): void {
    snackbar.show(t('b25.failed', { error: errorMessage(error) }), { duration: 8000 });
  }

  async function readStatus(): Promise<void> {
    try {
      status = await getBtRemoteStatus(http);
    } catch {
      // The connection banner says when the Hub is out of reach; the next poll tries again.
    }
  }

  async function load(): Promise<void> {
    loadError = null;
    try {
      const [map, list] = await Promise.all([getBtRemoteMap(http), getActivities(http)]);
      saved = draft = map;
      activities = list.activities.filter((activity) => activity.id !== POWER_OFF_ID);
    } catch (error) {
      loadError = errorMessage(error);
    }
  }

  async function act(call: () => Promise<unknown>): Promise<void> {
    try {
      await call();
    } catch (error) {
      fail(error);
    }
    await readStatus();
  }

  function scan(): void {
    note = null;
    void act(() => startBtRemoteScan(http));
  }

  function pair(addr: string): void {
    note = t('b25.pairing_with', { addr });
    void act(() => pairBtRemote(http, addr));
  }

  /** The Hub took the address out of its map file: the editor's copies lose it too. */
  function unpair(): void {
    confirmUnpair = false;
    void act(async () => {
      await unpairBtRemote(http);
      if (saved) saved = withoutAddress(saved);
      draft = withoutAddress(draft);
      note = t('b25.unpaired');
    });
  }

  function apply(binding: BtKeyBinding | null): void {
    draft = withBinding(draft, context, picked!.id, binding);
    picked = null;
  }

  function runAutoMap(): void {
    const device = devices.find((each) => each.id === autoDevice);
    if (!device) return;
    const result = autoMap(draft, context, device);
    draft = result.map;
    snackbar.show(
      result.count ? t('b25.auto_mapped', { count: result.count }) : t('b25.auto_mapped_none'),
    );
  }

  /**
   * Saves the editor's keys with the remote the Hub has pinned now: pairing writes its address into
   * the same file, so a copy read before it must not bring the old one back. Reads the map again
   * to show what the Hub stored.
   */
  async function save(): Promise<void> {
    saving = true;
    try {
      const current = await getBtRemoteMap(http);
      await saveBtRemoteMap(http, { ...draft, remote: current.remote ?? draft.remote });
      saved = draft = await getBtRemoteMap(http);
      snackbar.show(t('b25.saved'));
    } catch (error) {
      fail(error);
    } finally {
      saving = false;
    }
  }

  onMount(() => {
    void readStatus();
    void load();
    timer = setInterval(() => void readStatus(), pollMs);
  });
  onDestroy(() => clearInterval(timer));
</script>

<BtServiceBanner {http} {snackbar} running={status?.running} />

<div class="layout">
  <div class="pairing">
    <B25PairingSection
      {status}
      name={remoteName}
      {pinned}
      {note}
      onscan={scan}
      onstop={() => void act(() => stopBtRemoteScan(http))}
      onpair={pair}
      onunpair={() => (confirmUnpair = true)}
    />
  </div>

  <div class="context">
    <SectionLabel label={t('b25.mapping')} />
    {#if loadError}
      <Banner
        tone="error"
        message={t('b25.load_failed', { error: loadError })}
        action={{ label: t('actions.retry'), onclick: () => void load() }}
      />
    {/if}
    <div class="panel">
      <SelectField
        label={t('b25.context')}
        hint={t('b25.context_hint')}
        options={contextOptions}
        bind:value={context}
      />
    </div>
  </div>

  <div class="picture">
    <p class="live" aria-live="polite">
      {#if lastPressed}
        {t('remote_map.live_last', { key: lastPressed })}
      {:else if status?.remote?.connected}
        {t('remote_map.live_hint')}
      {/if}
    </p>
    <B25Picture {describe} pressed={live.pressed} onpick={(key) => (picked = key)} />
    <BtOtherKeys {describe} pressed={live.pressed} onpick={(key) => (picked = key)} />
  </div>

  <div class="auto">
    <SectionLabel label={t('b25.auto_map')} />
    <div class="panel">
      <SelectField
        label={t('terms.device')}
        hint={t('b25.auto_map_hint')}
        options={deviceOptions}
        bind:value={autoDevice}
      />
      <div class="buttons">
        <Button variant="tonal" disabled={!autoDevice || !saved} onclick={runAutoMap}>
          {t('b25.auto_map')}
        </Button>
        <Button variant="outlined" disabled={!saved} onclick={() => (confirmClear = true)}>
          {t('b25.clear_all')}
        </Button>
      </div>
    </div>
  </div>
</div>

<SaveBar label={t('b25.save')} {dirty} {saving} onsave={() => void save()} />

<B25KeySheet
  keyName={picked ? keyName(picked) : null}
  contextName={activityName(context)}
  binding={picked ? bindingOf(draft, context, picked.id) : undefined}
  {devices}
  {activities}
  onapply={apply}
  onclose={() => (picked = null)}
/>

{#if confirmClear}
  <Dialog
    open
    title={t('b25.clear_title')}
    message={t('b25.clear_message')}
    confirmLabel={t('b25.clear_all')}
    cancelLabel={t('actions.cancel')}
    destructive
    onconfirm={() => {
      confirmClear = false;
      draft = withoutBindings(draft);
      snackbar.show(t('b25.cleared'));
    }}
    oncancel={() => (confirmClear = false)}
  />
{/if}

{#if confirmUnpair}
  <Dialog
    open
    title={t('b25.unpair_title', { name: remoteName })}
    message={t('b25.unpair_message')}
    confirmLabel={t('b25.unpair')}
    cancelLabel={t('actions.cancel')}
    destructive
    onconfirm={unpair}
    oncancel={() => (confirmUnpair = false)}
  />
{/if}

<style>
  .layout {
    display: grid;
    grid-template-areas: 'pairing' 'context' 'picture' 'auto';
    gap: var(--space-6);
  }

  .pairing {
    grid-area: pairing;
  }

  .context {
    grid-area: context;
  }

  .auto {
    grid-area: auto;
  }

  .picture {
    grid-area: picture;
  }

  /* The picture beside the rest, from the medium window size (docs/UI_DESIGN.md 6.1). */
  @media (min-width: 840px) {
    .layout {
      grid-template-areas: 'pairing picture' 'context picture' 'auto picture';
      grid-template-columns: minmax(0, 1fr) 320px;
      grid-template-rows: auto auto 1fr;
    }
  }

  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .buttons {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .live {
    min-height: 1.4em;
    margin: 0 0 var(--space-2);
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    text-align: center;
  }
</style>
