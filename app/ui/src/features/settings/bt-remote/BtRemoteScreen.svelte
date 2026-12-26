<script lang="ts">
  import infoIcon from '@phosphor-icons/core/assets/regular/info.svg?raw';
  import { onDestroy, onMount, untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import SaveBar from '../../../lib/components/SaveBar.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { appSnackbar, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import { formatList, t } from '../../../lib/i18n/index.svelte';
  import { guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { ScreenProps } from '../../../lib/router/routes';
  import { getActivities, POWER_OFF_ID } from '../../../lib/services/activities';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { appHubHttp, appInventory, appSession } from '../../../lib/services/app-hub';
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
  import { getButtonMap, saveButtonMap } from '../../../lib/services/button-maps';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import type { SessionStore } from '../../../lib/services/session.svelte';
  import { getRfStatus } from '../../../lib/services/rf';
  import { isRemote, rfSlots } from '../../../lib/services/rf-status';
  import type {
    Activity,
    BtKeyBinding,
    BtRemoteMap,
    BtRemoteStatus,
    RemoteSlotMap,
    RfStatus,
  } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { bindingValueSpec, nameWithStep } from '../../devices/ha-value';
  import { BT_REMOTE, LivePress } from '../remotes/live-press.svelte';
  import { BT_KEYS } from './bt-layouts';
  import { keyName, type BtKey } from './b25-keys';
  import { consumerKey, isConsumerId, mappedConsumerKeys, reportedName } from './consumer-keys';
  import {
    autoMap,
    bindingActivity,
    bindingDevice,
    bindingKind,
    bindingOf,
    DEFAULT_CONTEXT,
    keyState,
    resolvedActivities,
    withBinding,
    withLayerSlot,
    withoutAddress,
    withoutBindings,
    type MapSection,
  } from './b25-map';
  import { deviceTransports } from '../../../lib/services/devices';
  import { canReceiveTyping, hasAddress, sameAddress } from '../bluetooth/bt-model';
  import { pinnedAddress } from './b25-status';
  import B25KeySheet from './B25KeySheet.svelte';
  import B25PairingSection from './B25PairingSection.svelte';
  import BtServiceBanner from '../bluetooth/BtServiceBanner.svelte';
  import {
    isValidLayerName,
    withLayer,
    withoutLayer,
    withRenamedLayer,
  } from '../remotes/button-map';
  import KeyLayerPicker from '../remotes/KeyLayerPicker.svelte';
  import RemoteTabs, { BT_TAB } from '../remotes/RemoteTabs.svelte';
  import { keyName as rfKeyName } from '../remotes/remote-drawings';
  import { remoteName as rfRemoteName, slotLabel } from '../remotes/slot-summary';
  import { layerSources, type LayerSource } from './layer-sources';
  import LayerApiSheet from './LayerApiSheet.svelte';
  import BtKeyLayout from './BtKeyLayout.svelte';

  /**
   * Settings, Remotes, Bluetooth remote (docs/UI_INVENTORY.md 10): status, pairing and
   * the map of all supported keys for each activity and key layer, edited here and saved as a whole.
   * A key pressed on the remote lights and opens its sheet if none is open.
   */
  /** The layer picker's values for the activity's keys (Default) and for its own layer. */
  const OFF = '';
  const DEFAULT_LAYER = '*';

  interface Props extends Partial<ScreenProps> {
    http?: BtRemoteHttp;
    /** The Hub's last button event (docs/API.md 10.13) and its other remotes. */
    hub?: Partial<Pick<HubStore, 'lastButton' | 'rfStatus'>>;
    inventory?: Pick<InventoryStore, 'devices' | 'follow'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    /** The scan and the pairing are only seen by reading the status again. */
    pollMs?: number;
    /** Whether sign-in is on, so a call from an app needs a token. */
    session?: Pick<SessionStore, 'status'>;
    /** The Hub's address in the calls an app makes: this app's, as it reaches the Hub. */
    hubUrl?: string;
  }

  let {
    params,
    http = appHubHttp,
    hub = getHub(),
    inventory = appInventory(),
    snackbar = appSnackbar(),
    pollMs = 2000,
    session = appSession(),
    hubUrl = appHubHttp.baseUrl || window.location.origin,
  }: Props = $props();

  let status = $state.raw<BtRemoteStatus | null>(null);
  /** The map as the Hub stores it, and the editor's copy. */
  let saved = $state.raw<BtRemoteMap | null>(null);
  let draft = $state.raw<BtRemoteMap>({});
  let activities = $state.raw<Activity[]>([]);
  /** The RF remotes whose key layers this one can share; none before the Hub answers. */
  let rf = $state.raw<RfStatus | null>(null);
  /** The map of the RF remote whose layers this one shares: its layers and the keys turning them on. */
  let slotMap = $state.raw<RemoteSlotMap | null>(null);
  let loadError = $state<string | null>(null);
  let activityId = $state(untrack(() => params?.['activity'] ?? DEFAULT_CONTEXT));
  /**
   * The key layer shown: OFF, the activity's keys (its Default layer, shown first whenever an
   * activity is chosen), DEFAULT_LAYER, the activity's own layer in the map, or a named one.
   */
  let layerPick = $state(OFF);
  /** Asked for by "Key layers": a map that has layers shows them anyway. */
  let layersAsked = $state(false);
  let layerError = $state('');
  /** The calls that turn the layer shown on from an app, open in a sheet. */
  let apiOpen = $state(false);
  let picked = $state<BtKey | null>(null);
  /** The keys the Hub has no name for: those the map has, and those pressed since the page opened. */
  let consumerIds = $state.raw<string[]>([]);
  let note = $state<string | null>(null);
  let saving = $state(false);
  let confirmClear = $state(false);
  let confirmUnpair = $state(false);
  let autoDevice = $state('');
  let timer: ReturnType<typeof setInterval> | undefined;

  const devices = $derived(inventory.devices ?? []);
  const dirty = $derived(saved !== null && JSON.stringify(draft) !== JSON.stringify(saved));
  const pinned = $derived(pinnedAddress(status, saved));
  const typingTargets = $derived(
    sameAddress(draft.keyboard?.source, pinned) ? draft.keyboard?.targets : undefined,
  );
  const typingDevices = $derived.by(() => {
    const ids = activities.find((activity) => activity.id === activityId)?.deviceIds ?? [];
    return devices.filter((device) => {
      if (!ids.includes(device.id) || !hasAddress(device.bdaddr)) return false;
      const host = status?.hosts?.find((each) => sameAddress(device.bdaddr, each.addr));
      return deviceTransports(device).includes('bluetooth') && canReceiveTyping(host);
    });
  });

  function setTypingTarget(id: string): void {
    const targets = { ...typingTargets };
    if (id) targets[activityId] = id;
    else delete targets[activityId];
    const next = { ...draft };
    if (Object.keys(targets).length) next.keyboard = { source: pinned, targets };
    else delete next.keyboard;
    draft = next;
  }

  const layerNames = $derived(Object.keys(draft.layers ?? {}));
  /**
   * Layers stay out of sight until they are asked for or the map has some, and with no activity
   * chosen, as no layer comes on without one.
   */
  const showLayers = $derived(
    activityId !== DEFAULT_CONTEXT && (layersAsked || layerNames.length > 0),
  );
  const inLayer = $derived(showLayers && layerPick !== OFF);
  const section = $derived<MapSection>(inLayer ? 'layers' : 'activities');
  /** The layer's key in the map: the activity's own layer is named after the activity. */
  const layer = $derived(layerPick === DEFAULT_LAYER ? activityId : layerPick);
  /** The activity or the layer whose keys the grid shows. */
  const context = $derived(inLayer ? layer : activityId);
  /** The Harmony remotes paired with the Hub, whose key layers this remote can share. */
  const harmonyRemotes = $derived(rf?.running ? rfSlots(rf).filter(isRemote) : []);
  /**
   * The RF slot whose layers this remote shares, chosen for the user: the one the map names while
   * its remote is paired, or else the first paired; none without one, and the remote keeps layers
   * of its own. While hub_rf has not answered, or does not run, the map's stays.
   */
  const shareSlot = $derived.by((): number | null => {
    if (!rf?.running) return draft.layerSlot ?? null;
    const named = harmonyRemotes.find(({ slot }) => slot === draft.layerSlot);
    return (named ?? harmonyRemotes[0])?.slot ?? null;
  });
  const shareRemote = $derived(harmonyRemotes.find(({ slot }) => slot === shareSlot));
  /** The shared remote's named layers this map has no keys in yet. */
  const sharedNames = $derived(
    shareSlot === null
      ? []
      : Object.keys(slotMap?.layers ?? {}).filter(
          (name) => isValidLayerName(name) && !layerNames.includes(name),
        ),
  );
  const namedLayers = $derived([...layerNames.filter(isValidLayerName), ...sharedNames]);
  const remoteName = $derived(status?.name ?? saved?.remote?.name ?? t('bt.ble_remote'));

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
      case 'none':
        return t('b25.action_nothing');
      case 'device_cmd': {
        const id = bindingDevice(binding) ?? '';
        const command = String(binding?.command ?? '');
        const device = devices.find((each) => each.id === id);
        const spec = binding ? bindingValueSpec(device, { ...binding, command }, devices) : null;
        const by = spec?.kind === 'slider' ? binding?.by : undefined;
        return t('b25.action_device', {
          command: nameWithStep(command, spec, by),
          device: deviceName(id),
        });
      }
      case 'activity_start':
        return t('b25.action_start', { activity: activityName(bindingActivity(binding) ?? '') });
      case 'activity_stop':
        return t('terms.turn_off');
      case 'layer_toggle':
        return binding?.layer
          ? t('b25.action_layer', { layer: binding.layer })
          : t('remotes.action_layer_toggle');
      case 'other':
        return t('b25.action_other', { action: String(binding?.action ?? binding?.type) });
    }
  }

  const consumerKeys = $derived(
    consumerIds.map(consumerKey).filter((key): key is BtKey => key !== null),
  );

  /** Such a key keeps its place while the page is open, also once it is cleared. */
  function showConsumerKeys(ids: string[]): void {
    consumerIds = [...new Set([...consumerIds, ...ids])].sort();
  }

  const findKey = (id: string | null) => [...BT_KEYS, ...consumerKeys].find((key) => key.id === id);

  /** A key unmapped in an activity is described by the default it falls back to. */
  function describe(key: BtKey) {
    const state = keyState(draft, context, key.id, section);
    const from = state === 'inherited' ? DEFAULT_CONTEXT : context;
    return { state, action: actionText(bindingOf(draft, from, key.id, section)) };
  }

  /**
   * Default (the activity's keys), the activity's own layer (which a toggle without a target turns
   * on; in the map once a key is bound in it), then the named layers, those of the shared remote
   * and those of activities the Hub no longer has. Another activity's own layer is reached by
   * choosing that activity.
   */
  const layerOptions = $derived([
    { value: OFF, label: t('b25.layer_base') },
    { value: DEFAULT_LAYER, label: t('b25.layer_activity') },
    ...[...layerNames, ...sharedNames]
      .filter((name) => !activities.some(({ id }) => id === name))
      .map((name) => ({
        value: name,
        label: isValidLayerName(name) ? name : t('b25.missing', { id: name }),
      })),
  ]);
  const layerLabel = $derived(
    layerPick === DEFAULT_LAYER
      ? t('b25.layer_activity_of', { activity: activityName(activityId) })
      : (layerOptions.find(({ value }) => value === layerPick)?.label ?? layerPick),
  );
  $effect(() => {
    if (!layerOptions.some(({ value }) => value === layerPick)) layerPick = OFF;
  });

  /** A choice only with two Harmony remotes or more: with one, the layers are its. */
  const shareOptions = $derived(
    harmonyRemotes.map((slot) => ({ value: String(slot.slot), label: slotLabel(slot) })),
  );

  /** A key by its name, in the grid; one the Hub does not name by its map name. */
  const btKeyName = (id: string) => {
    const key = BT_KEYS.find((each) => each.id === id) ?? consumerKey(id);
    return key ? keyName(key) : id.charAt(0).toUpperCase() + id.slice(1).replaceAll('_', ' ');
  };

  /** One line of "Turned on by": the keys, which remote, and in which activities for a named layer. */
  function sourceLine(
    sources: LayerSource[],
    name: (key: string) => string,
    remote: string | null,
  ) {
    const keys = formatList(
      sources.map(({ key }) => name(key)),
      'disjunction',
    );
    const ids = [...new Set(sources.flatMap(({ activities }) => activities))];
    const where =
      layerPick !== DEFAULT_LAYER && !ids.includes(DEFAULT_CONTEXT)
        ? formatList(ids.map(activityName))
        : '';
    if (remote === null) {
      return where
        ? t('b25.layer_on_here_in', { keys, activities: where })
        : t('b25.layer_on_here', { keys });
    }
    return where
      ? t('b25.layer_on_rf_in', { keys, remote, activities: where })
      : t('b25.layer_on_rf', { keys, remote });
  }

  /**
   * What turns the layer shown on: keys of this remote, keys of the Harmony remote it shares the
   * layers of, and an app or Home Assistant through the Hub's API (POST /api/rf/layer), which
   * reaches shared layers only.
   */
  const sourceLines = $derived.by(() => {
    if (!inLayer) return [];
    const name = layerPick === DEFAULT_LAYER ? '' : layerPick;
    const lines: { text: string; api?: boolean }[] = [];
    // This remote's keys first: those that turn the layer on, or how to set one.
    const here = layerSources(resolvedActivities(draft), name, activityId);
    lines.push({
      text: here.length ? sourceLine(here, btKeyName, null) : t('b25.layer_on_key_none'),
    });
    if (shareSlot !== null) {
      const there = layerSources(slotMap?.activities, name, activityId);
      const remote = shareRemote ? rfRemoteName(shareRemote) : t('rf.slot', { slot: shareSlot });
      if (there.length) lines.push({ text: sourceLine(there, rfKeyName, remote) });
      lines.push({
        text: name ? t('b25.layer_on_api', { name }) : t('b25.layer_on_api_activity'),
        api: true,
      });
    }
    return lines;
  });
  /** The call an app makes for the layer shown, with the shared slot. */
  const layerCall = $derived({
    hubUrl,
    slot: shareSlot ?? 0,
    name: layerPick === DEFAULT_LAYER ? '' : layerPick,
    token: session.status !== 'open',
  });
  const infoPaths = phosphorPaths(infoIcon);

  function createLayer(name: string): boolean {
    layerError = isValidLayerName(name) ? '' : t('remotes.layer_name_invalid');
    if (layerError) return false;
    draft = withLayer(draft, name);
    layerPick = name;
    return true;
  }

  const live = new LivePress(untrack(() => hub.lastButton ?? null));
  onDestroy(() => live.dispose());
  const keyIds = BT_KEYS.map((key) => key.id);
  /** The last key pressed on the remote, with what it does in the context shown then. */
  let lastPressed = $state('');
  $effect(() => {
    const event = hub.lastButton ?? null;
    untrack(() => {
      // Keep the wire name for LivePress so the release matches even on an older Hub.
      const button = event?.button;
      const generic = typeof button === 'string' && isConsumerId(button);
      const id = live.take(event, BT_REMOTE, generic ? [button] : keyIds);
      if (!id) return;
      const name = reportedName(id);
      if (generic && name === id) showConsumerKeys([id]);
      const key = findKey(name);
      if (!key) return;
      const { action } = describe(key);
      lastPressed = action ? `${keyName(key)}: ${action}` : keyName(key);
      if (context) picked ??= key;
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
      showConsumerKeys(mappedConsumerKeys(map));
      activities = list.activities.filter((activity) => activity.id !== POWER_OFF_ID);
      // The address may name an activity the Hub no longer has.
      if (!activities.some(({ id }) => id === activityId)) activityId = DEFAULT_CONTEXT;
    } catch (error) {
      loadError = errorMessage(error);
    }
  }

  async function readRf(): Promise<void> {
    try {
      rf = await getRfStatus(http);
    } catch {
      // Without it the layers stay shared, or this remote's own, as the map says.
    }
  }

  // The shared remote's map, read again when another remote is shared; without it the layer list
  // and "Turned on by" leave that remote's layers and keys out.
  $effect(() => {
    const slot = shareSlot;
    slotMap = null;
    if (slot === null) return;
    getButtonMap(http, slot).then(
      (map) => {
        if (shareSlot === slot) slotMap = map;
      },
      () => {},
    );
  });

  /**
   * Adds to the shared remote's map, with no keys, the named layers this map has and it lacks:
   * hub_rf turns on only a layer the slot's map has (docs/API.md 7.6), so a key of this remote or
   * an app could not turn the layer on. A slot with no map of its own is left so.
   */
  async function addSharedLayers(slot: number, names: string[]): Promise<void> {
    const map = await getButtonMap(http, slot);
    const missing = names.filter((name) => !map.layers?.[name]);
    if (!missing.length || !Object.keys(map.activities).length) return;
    const layers = { ...map.layers, ...Object.fromEntries(missing.map((name) => [name, {}])) };
    await saveButtonMap(http, slot, { ...map, layers });
    if (shareSlot === slot) slotMap = { ...map, layers };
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
    draft = withBinding(draft, context, picked!.id, binding, section);
    picked = null;
  }

  function runAutoMap(): void {
    const device = devices.find((each) => each.id === autoDevice);
    if (!device) return;
    const result = autoMap(draft, context, device, section);
    draft = result.map;
    snackbar.show(
      result.count ? t('b25.auto_mapped', { count: result.count }) : t('b25.auto_mapped_none'),
    );
  }

  /**
   * Saves the editor's keys with the remote the Hub has pinned now: pairing writes its address into
   * the same file, so a copy read before it must not bring the old one back. The layers are shared
   * with the Harmony remote chosen for them, whose map gets the named layers first. Reads the map
   * again to show what the Hub stored.
   */
  async function save(): Promise<void> {
    saving = true;
    try {
      const current = await getBtRemoteMap(http);
      const next = withLayerSlot(draft, shareSlot);
      if (shareSlot !== null && rf?.running) {
        await addSharedLayers(shareSlot, Object.keys(next.layers ?? {}).filter(isValidLayerName));
      }
      await saveBtRemoteMap(http, { ...next, remote: current.remote ?? draft.remote });
      saved = draft = await getBtRemoteMap(http);
      showConsumerKeys(mappedConsumerKeys(saved));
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
    void readRf();
    timer = setInterval(() => void readStatus(), pollMs);
  });
  onDestroy(() => clearInterval(timer));
</script>

<RemoteTabs selected={BT_TAB} {activityId} status={hub.rfStatus ?? rf} btStatus={null} />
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
        value={activityId}
        onchange={(id) => {
          activityId = id;
          layerPick = OFF;
        }}
      />
      {#if activityId !== DEFAULT_CONTEXT}
        <SelectField
          label={t('b25.typing')}
          hint={t('b25.typing_hint')}
          disabled={!pinned}
          options={[
            { value: OFF, label: t('b25.typing_off') },
            ...typingDevices.map(({ id, name }) => ({ value: id, label: name })),
          ]}
          value={typingTargets?.[activityId] ?? OFF}
          onchange={setTypingTarget}
        />
      {/if}
      {#if showLayers}
        <KeyLayerPicker
          bind:layer={layerPick}
          {layerNames}
          options={layerOptions}
          oncreate={createLayer}
          onrename={(name) => {
            draft = withRenamedLayer(draft, layerPick, name);
            layerPick = name;
          }}
          ondelete={() => (draft = withoutLayer(draft, layerPick))}
        />
        {#if layerError}
          <p class="error" role="alert">{layerError}</p>
        {/if}
        {#if inLayer}
          <div class="sources">
            <p class="note" id="layer-sources">{t('b25.layer_on_by')}</p>
            <ul class="note" aria-labelledby="layer-sources">
              {#each sourceLines as line (line.text)}
                <li>
                  {#if line.api}
                    <!-- The info button stays with the last word, never on a line of its own. -->
                    {@const cut = line.text.lastIndexOf(' ') + 1}
                    {line.text.slice(0, cut)}<span class="tail">
                      {line.text.slice(cut)}<IconButton
                        aria-label={t('b25.api_more')}
                        variant="ghost"
                        class="info"
                        onclick={() => (apiOpen = true)}
                      >
                        {#snippet icon()}<Icon paths={infoPaths} />{/snippet}
                      </IconButton>
                    </span>
                  {:else}
                    {line.text}
                  {/if}
                </li>
              {/each}
            </ul>
          </div>
        {/if}
        {#if !inLayer}
          <p class="note">{t('b25.layer_hint')}</p>
        {/if}
        {#if shareOptions.length > 1}
          <SelectField
            label={t('b25.layers_from')}
            hint={t('b25.layers_from_hint')}
            options={shareOptions}
            value={String(shareSlot ?? '')}
            onchange={(slot) => (draft = withLayerSlot(draft, Number(slot)))}
          />
        {/if}
      {:else if activityId !== DEFAULT_CONTEXT}
        <div>
          <Button size="small" variant="text" onclick={() => (layersAsked = true)}>
            {t('b25.layers_show')}
          </Button>
        </div>
      {/if}
    </div>
  </div>

  <div class="grid">
    <p class="live" aria-live="polite">
      {#if lastPressed}
        {t('remote_map.live_last', { key: lastPressed })}
      {:else if status?.remote?.connected}
        {t('remote_map.live_hint')}
      {/if}
    </p>
    <BtKeyLayout
      extra={consumerKeys}
      {describe}
      {inLayer}
      pressed={live.pressed && reportedName(live.pressed)}
      onpick={(key) => (picked = context ? key : null)}
    />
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
        <Button variant="tonal" disabled={!autoDevice || !saved || !context} onclick={runAutoMap}>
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
  context={inLayer
    ? t('b25.sheet_layer', { layer: layerLabel })
    : t('b25.sheet_context', { activity: activityName(activityId) })}
  {inLayer}
  layerNames={namedLayers}
  binding={picked ? bindingOf(draft, context, picked.id, section) : undefined}
  {devices}
  {activities}
  onapply={apply}
  onclose={() => (picked = null)}
/>

<LayerApiSheet open={apiOpen && inLayer} call={layerCall} onclose={() => (apiOpen = false)} />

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
    grid-template-areas: 'pairing' 'context' 'grid' 'auto';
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

  .grid {
    grid-area: grid;
  }

  /* The grid beside the rest, from the medium window size (docs/UI_DESIGN.md 6.1). */
  @media (min-width: 840px) {
    .layout {
      grid-template-areas: 'pairing grid' 'context grid' 'auto grid';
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

  .note,
  .error {
    margin: 0;
    font-size: var(--size-caption);
  }

  .sources ul {
    margin: var(--space-1) 0 0;
    padding-inline-start: var(--space-5);
  }

  .tail {
    white-space: nowrap;
  }

  /* The info button sits in the line, as tall as the touch target it keeps. */
  .sources li :global(.info) {
    vertical-align: middle;
    margin-block: calc(var(--space-2) * -1);
    color: var(--primary);
  }

  .note {
    color: var(--text-variant);
  }

  .error {
    color: var(--error);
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
