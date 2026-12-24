<script lang="ts">
  import { onDestroy, untrack, type Snippet } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { loadRemoteRenderer } from '../../../lib/services/remote-renderer';
  import type {
    Activity,
    ButtonEvent,
    Device,
    RemoteKeyBinding,
    RemoteSlotConfig,
    RemoteSlotMap,
    RfSlot,
  } from '../../../lib/services/types';
  import BindingEditor from './BindingEditor.svelte';
  import {
    HOME_KEYS,
    holdsOnly,
    inheritedBinding,
    isBound,
    noneAction,
    OFF_ID,
    OFF_KEY,
    resolveBinding,
    startPageOf,
    withActivityKey,
    withBinding,
    withStartPage,
  } from './binding-source';
  import ButtonMapContext from './ButtonMapContext.svelte';
  import {
    activityDeviceIds,
    activityDeviceOrder,
    devicesInSlotOrder,
    remoteDevices,
    slotDeviceOrder,
    withActivityDeviceOrder,
    withSlotDeviceOrder,
  } from './device-order';
  import DeviceOrderList from './DeviceOrderList.svelte';
  import {
    copyOf,
    deviceById,
    isValidLayerName,
    keyMapOf,
    screenItemDraft,
    screenListOf,
    startableActivities,
    summarizeBinding,
    withLayer,
    withoutLayer,
    withRenamedLayer,
    withScreenItem,
    type MapContext,
    type MappingScope,
    type Names,
    type ScreenListKind,
  } from './button-map';
  import KeyPanel, { SOURCE_LABELS } from './KeyPanel.svelte';
  import { LivePress } from './live-press.svelte';
  import PadSection from './PadSection.svelte';
  import PresetSheet from './PresetSheet.svelte';
  import { numbersDevice, presetBinding, type PresetChange, type PresetKind } from './presets';
  import type { KeyState } from './RemotePicture.svelte';
  import RemoteKeysView from './RemoteKeysView.svelte';
  import ScreenButtonList from './ScreenButtonList.svelte';
  import { shownPictures } from './shown-pictures';
  import { newButtonDevice, type ScreenButtonsAt } from './screen-buttons';
  import { isHeadless, KEYBOARD, keyName, remoteModel } from './remote-drawings';
  import { navKeysOf, navRoleOf, withDefaultNavKeys, withNavKey } from './nav-keys';
  import NavKeysPanel from './NavKeysPanel.svelte';

  /**
   * The keys of one slot's map in a context (an activity, Off, a device or a key layer): the
   * remote's picture, the selected key, its editor and the presets. Edits change `map` only; the
   * page saves it. A key pressed on the physical remote lights in the picture and, when no editor
   * is open, becomes the selected key.
   */
  interface Props {
    map: RemoteSlotMap;
    remote: RfSlot | undefined;
    config: RemoteSlotConfig;
    activities: Activity[];
    devices: readonly Device[];
    http: Pick<HubHttpClient, 'get' | 'baseUrl'>;
    loadRenderer?: typeof loadRemoteRenderer;
    /** The activity the map opens on; the Off context by default. */
    activityId?: string;
    /** The Hub's last button event (docs/API.md 10.13). */
    button?: ButtonEvent | null;
    /** What the page adds after the keys' own sections. */
    children?: Snippet;
  }

  let {
    map = $bindable(),
    remote,
    config,
    activities,
    devices,
    http,
    loadRenderer,
    activityId = $bindable(OFF_ID),
    button = null,
    children,
  }: Props = $props();

  let scope = $state<MappingScope>('activity');
  let deviceId = $state('');
  let layer = $state('');
  let selected = $state('Select');
  /** The key in the editor: a key of the map, or a screen button or favourite of the activity. */
  let editing = $state<{ key: string; item?: { kind: ScreenListKind; index: number } } | null>(
    null,
  );
  let preset = $state<PresetKind | null>(null);
  let layerError = $state('');

  const model = $derived(remoteModel(remote));
  /** A touch remote ends the activity on Off itself; the others send Off as a key. */
  const offIsKey = $derived(model !== 'touch');
  const headless = $derived(isHeadless(config));
  /** No screen: no device pages, no screen buttons, no confirmation on the screen. */
  const screenless = $derived(model !== 'touch' || headless);
  const at = $derived<MapContext>({ scope, activityId, deviceId, layer });
  const names = $derived<Names>({ activities, devices });
  const layerNames = $derived(Object.keys(map.layers ?? {}));
  /** The touchscreen is off: the remote moves through the screen with its keys only. */
  const touchOff = $derived(config['touchEnabled'] === false || config['touch'] === 0);
  /** An activity (or Off) of a remote with a screen: its navigation keys can be set. */
  const navEditable = $derived(!screenless && scope === 'activity');
  const noLayer = $derived(scope === 'layer' && !layer);
  /** Whose on-screen buttons the page edits: an activity's (Off has none) or a device page's. */
  const screenAt = $derived.by((): ScreenButtonsAt | null => {
    if (screenless) return null;
    if (scope === 'device') return deviceId ? { scope, deviceId } : null;
    return scope === 'activity' && activityId !== OFF_ID ? { scope, activityId } : null;
  });

  const live = new LivePress(untrack(() => button));
  onDestroy(() => live.dispose());
  /** The slot's remote reported it has no gesture screen (an older software). */
  const gesturesMissing = $derived(remote?.active === true && remote.gestures !== true);
  /** The slot's remote reports device_icons support (active remotes without it need an update). */
  const remoteDeviceIcons = $derived(!(remote?.active === true && remote.device_icons !== true));
  /** The keys the page shows now, to match the Hub's key names to. */
  const shownKeys = $derived(
    shownPictures(model, headless, at, gesturesMissing).drawings.flatMap((pad) =>
      pad.keys.map((key) => key.id),
    ),
  );
  /**
   * The last key pressed on the remote and its binding in the context shown then: a later edit or
   * context change announces nothing.
   */
  let lastPressed = $state('');
  const slotNumber = $derived(remote?.slot);
  $effect(() => {
    const event = button;
    untrack(() => {
      const key = live.take(event, slotNumber, shownKeys);
      if (key === null) return;
      lastPressed = keyState(key).label;
      if (editing === null && preset === null) selected = key;
    });
  });

  // A remote without a screen browses no device: its keys use the activity maps only.
  $effect(() => {
    if (screenless && scope === 'device') scope = 'activity';
  });
  $effect(() => {
    if (!devices.some((device) => String(device.id) === deviceId)) {
      deviceId = String(devices[0]?.id ?? '');
    }
  });
  $effect(() => {
    if (!layerNames.includes(layer)) layer = layerNames[0] ?? '';
  });

  /** A navigation key of the activity shown: it drives the screen there and is never sent. */
  const reserved = (id: string) => navEditable && navRoleOf(map, activityId, id) !== null;
  const resolve = (id: string) => resolveBinding(map, at, id, devices, { offIsKey });
  /** Off's press ends the activity: with none bound, or bound to a long or double press only. */
  function fixedTap(id: string): string | null {
    const { source, binding } = resolve(id);
    const ends = source === 'fixed' || (id === OFF_KEY && holdsOnly(binding));
    return ends ? t('remote_map.turns_off') : null;
  }

  function keyState(id: string): KeyState {
    const resolved = resolve(id);
    const summary = summarizeBinding(resolved.binding, names, fixedTap(id));
    const now = reserved(id)
      ? t('remote_map.source_reserved')
      : `${summary} (${t(SOURCE_LABELS[resolved.source])})`;
    return {
      label: `${keyName(id, model)}: ${now}`,
      source: resolved.source,
      bound: resolved.source === 'fixed' || isBound(resolved.binding),
      multi: Boolean(resolved.binding?.longPress || resolved.binding?.doublePress),
      reserved: reserved(id),
    };
  }

  /** A touch remote never sends Off: the map has nothing to give it. */
  const editable = (id: string) => !reserved(id) && !noLayer && (id !== OFF_KEY || offIsKey);

  function select(id: string): void {
    selected = id;
    if (editable(id)) editing = { key: id };
  }

  const editedBinding = $derived.by((): RemoteKeyBinding => {
    if (!editing) return {};
    if (editing.item) {
      return screenItemDraft(
        screenListOf(map, at, editing.item.kind, screenless)[editing.item.index]!,
      );
    }
    // Without a binding of its own, the key starts from the one it inherits: an edit of one press
    // keeps the others, as hub_rf then reads the context's binding whole.
    const own = keyMapOf(map, at)[editing.key];
    const start = own && typeof own === 'object' ? own : resolve(editing.key).binding;
    return start ? copyOf(start) : {};
  });

  function apply(binding: RemoteKeyBinding): void {
    const { key, item } = editing!;
    map = item
      ? withScreenItem(map, activityId, item.kind, item.index, binding)
      : withBinding(map, at, key, binding);
    editing = null;
  }

  const screenRows = (kind: ScreenListKind) =>
    screenListOf(map, at, kind, screenless).map((binding, index) => ({
      title: binding.label || binding.command || `#${index + 1}`,
      binding,
    }));

  /** The number keys are an activity's: on a touch remote, a running activity's (its pad). */
  const numbersEditable = $derived(
    scope === 'layer' ? !noLayer : scope === 'activity' && (screenless || activityId !== OFF_ID),
  );

  function applyPreset(device: string, changes: PresetChange[]): void {
    // a key already bound to the same command keeps its fixed value (presetBinding)
    const bound = deviceById(devices, device);
    map = changes.reduce(
      (next, change) => withBinding(next, at, change.key, presetBinding(bound, device, change)),
      map,
    );
    preset = null;
  }

  const activityOption = (name: string): unknown => map.activities[activityId]?.[name];

  /** The devices the remote is pushed, in its order (docs/API.md 7.6 "deviceOrder"). */
  const slotRows = $derived(
    devicesInSlotOrder(map, remoteDevices(devices)).map((device) => ({
      id: String(device.id),
      title: device.name,
    })),
  );
  /** The devices of the running activity's card on the remote, in its order. */
  const activityRows = $derived.by(() => {
    const activity = activities.find(({ id }) => String(id) === activityId);
    if (!activity) return [];
    const shown = new Map(remoteDevices(devices).map((device) => [String(device.id), device]));
    return activityDeviceIds(map, activity)
      .filter((id) => shown.has(id))
      .map((id) => ({ id, title: shown.get(id)!.name }));
  });

  function createLayer(name: string): boolean {
    if (!isValidLayerName(name)) {
      layerError = t('remotes.layer_name_invalid');
      return false;
    }
    layerError = '';
    map = withLayer(map, name);
    layer = name;
    return true;
  }
</script>

<div class="columns">
  <!-- What the page edits: above the remote, or beside it on a wide window. -->
  <div class="context">
    <ButtonMapContext
      bind:scope
      bind:activityId
      bind:deviceId
      bind:layer
      activities={startableActivities(activities)}
      devices={[...devices]}
      {layerNames}
      {screenless}
      oncreatelayer={createLayer}
      onrenamelayer={(name) => {
        map = withRenamedLayer(map, layer, name);
        layer = name;
      }}
      ondeletelayer={() => (map = withoutLayer(map, layer))}
    />
    {#if layerError}
      <p class="error" role="alert">{layerError}</p>
    {/if}

    <div class="presets">
      <Button
        size="small"
        variant="outlined"
        disabled={noLayer}
        onclick={() => (preset = 'navigation')}
      >
        {t('remote_map.preset_navigation')}
      </Button>
      {#if numbersEditable}
        <Button size="small" variant="outlined" onclick={() => (preset = 'numbers')}>
          {t('remote_map.preset_numbers')}
        </Button>
      {/if}
    </div>

    <p class="live" aria-live="polite">
      {#if lastPressed}
        {t('remote_map.live_last', { key: lastPressed })}
      {:else if remote?.active}
        {t('remote_map.live_hint')}
      {/if}
    </p>
  </div>
  <div class="picture">
    <RemoteKeysView
      {model}
      {headless}
      {at}
      keys={keyState}
      {selected}
      onselect={select}
      pressed={live.pressed}
      {gesturesMissing}
      numpadEnabled={!(config['numpadEnabled'] === false || config['numpad_enabled'] === 0)}
      numpadDisabled={Boolean(activityOption('numpadDisabled'))}
      startPage={startPageOf(map, activityId)}
      numpadDevice={String(activityOption('numpadDevice') ?? '')}
      onnumpad={(name, value) => (map = withActivityKey(map, activityId, name, value || null))}
      onstartpage={(page) => (map = withStartPage(map, activityId, page))}
      {http}
      {activities}
      {devices}
      remoteMap={map}
      {config}
      {loadRenderer}
    />
  </div>
  {#if model === 'smart_keyboard'}
    <div class="typing">
      <PadSection
        label={t('remote_map.keyboard')}
        hint={t('remote_map.keyboard_hint')}
        drawing={KEYBOARD}
        keys={keyState}
        {selected}
        onselect={select}
        pressed={live.pressed}
      />
    </div>
  {/if}
  <div class="side">
    <KeyPanel
      keyId={selected}
      {model}
      resolved={resolve(selected)}
      {scope}
      reserved={reserved(selected)}
      editable={editable(selected)}
      tap={fixedTap(selected)}
      {names}
      activity={activities.find(({ id }) => String(id) === activityId)?.name ??
        t('remotes.off_idle')}
      onedit={() => (editing = { key: selected })}
    />
    {#if navEditable}
      <NavKeysPanel
        keys={navKeysOf(map, activityId)}
        required={touchOff}
        off={activityId === OFF_ID}
        onchange={(role, key) => (map = withNavKey(map, activityId, role, key))}
        ondefaults={() => (map = withDefaultNavKeys(map, activityId))}
      />
    {/if}
    {#if screenAt}
      <ScreenButtonList
        bind:map
        at={screenAt}
        {devices}
        {names}
        {remoteDeviceIcons}
        deviceId={newButtonDevice(activityId, activities, devices)}
        onmultipress={screenAt.scope === 'activity'
          ? (index) =>
              (editing = {
                key: screenRows('screen_buttons')[index]!.title,
                item: { kind: 'screen_buttons', index },
              })
          : null}
      />
    {/if}
    {#if screenAt?.scope === 'activity'}
      <ScreenButtonList
        bind:map
        at={{ scope: 'favorites', activityId: screenAt.activityId }}
        {devices}
        {names}
        {remoteDeviceIcons}
        deviceId={newButtonDevice(activityId, activities, devices)}
        onmultipress={(index) =>
          (editing = {
            key: screenRows('favorites')[index]!.title,
            item: { kind: 'favorites', index },
          })}
      />
      <DeviceOrderList
        label={t('remote_map.activity_devices')}
        help={t('remote_map.activity_devices_help')}
        rows={activityRows}
        custom={activityDeviceOrder(map, activityId).length > 0}
        resetLabel={t('remote_map.activity_devices_reset')}
        empty={t('remote_map.activity_devices_none')}
        onchange={(ids) => (map = withActivityDeviceOrder(map, activityId, ids))}
      />
    {/if}
    {#if screenAt?.scope === 'device'}
      <DeviceOrderList
        label={t('remote_map.device_order')}
        help={t('remote_map.device_order_help')}
        rows={slotRows}
        custom={slotDeviceOrder(map).length > 0}
        resetLabel={t('remote_map.device_order_reset')}
        empty={t('remote_map.device_order_none')}
        onchange={(ids) => (map = withSlotDeviceOrder(map, ids))}
      />
    {/if}
    {@render children?.()}
  </div>
</div>

{#if editing}
  {@const own = editing.item ? null : resolve(editing.key)}
  {@const inherited = editing.item
    ? null
    : inheritedBinding(map, at, editing.key, devices, { offIsKey })}
  {@const none = own
    ? noneAction(editing.key, own, inherited, {
        offIsKey,
        inLayer: scope === 'layer',
        onPage: scope === 'device',
      })
    : null}
  <BindingEditor
    title={editing.item ? editing.key : keyName(editing.key, model)}
    binding={editedBinding}
    screenItem={editing.item !== undefined}
    pressDefault={editing.key === OFF_KEY && offIsKey && scope !== 'device' && none !== 'nothing'
      ? t('remote_map.turns_off')
      : null}
    {scope}
    {screenless}
    devices={[...devices]}
    {activities}
    {layerNames}
    fixedDevice={scope === 'device' ? deviceId : null}
    anyDevice={HOME_KEYS.has(editing.key)}
    inherited={inherited?.binding ?? null}
    {none}
    clearLabel={own?.source === 'here' ? t('remote_map.clear') : null}
    onapply={apply}
    onclose={() => (editing = null)}
  />
{/if}

{#if preset}
  <PresetSheet
    kind={preset}
    {names}
    own={keyMapOf(map, at)}
    fixedDevice={scope === 'device' ? deviceId : null}
    initialDevice={String(
      (preset === 'numbers' ? numbersDevice(devices) : undefined)?.id ?? devices[0]?.id ?? '',
    )}
    onapply={applyPreset}
    onclose={() => (preset = null)}
  />
{/if}

<style>
  .presets {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .columns {
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-5);
    align-items: start;
  }

  .context {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  /* One column: the controls keep the page's spacing above the remote. */
  @media (max-width: 899px) {
    .context {
      margin-block-end: calc(var(--space-4) - var(--space-5));
    }
  }

  /*
   * Wide: the remote, narrower, on the left from the top; the controls and the selected key on the
   * right, both in view without scrolling. From 900 px rather than the shell's 840 px expanded
   * class: the navigation rail takes some of the width the two columns need.
   */
  @media (min-width: 900px) {
    .columns {
      grid-template-columns: minmax(240px, 280px) minmax(0, var(--page));
      grid-template-areas:
        'picture context'
        'picture side';
      grid-template-rows: auto 1fr;
    }

    .context {
      grid-area: context;
    }

    .picture {
      grid-area: picture;
    }

    .side {
      position: sticky;
      top: var(--space-4);
      grid-area: side;
    }

    /* A Smart Keyboard's typing keys, too many for the remote's column: a row of their own. */
    .typing {
      grid-column: 1 / -1;
    }
  }

  .side {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .live {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .error {
    margin: 0;
    color: var(--error);
    font-size: var(--size-caption);
  }

  /* A sheet opened in this column lies over the page's bars. */
  .side:has(:global([aria-modal='true'])) {
    z-index: 3;
  }
</style>
