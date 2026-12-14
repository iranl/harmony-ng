<script lang="ts">
  import { onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { RouteParams } from '../../../lib/router/match';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { getButtonMap, isBluetoothSlot, saveButtonMap } from '../../../lib/services/button-maps';
  import { getInventory } from '../../../lib/services/devices';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getRemoteConfig, pushRemoteConfig } from '../../../lib/services/rf';
  import type {
    ActivitiesResponse,
    Activity,
    Device,
    RemoteKeyBinding,
    RemoteSlotConfig,
    RemoteSlotMap,
  } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import BindingEditor from './BindingEditor.svelte';
  import BindingList from './BindingList.svelte';
  import ButtonMapContext from './ButtonMapContext.svelte';
  import {
    copyOf,
    isValidLayerName,
    keyMapOf,
    remoteKeys,
    screenItemDraft,
    screenListOf,
    startableActivities,
    withBinding,
    withLayer,
    withoutLayer,
    withScreenItem,
    type MapContext,
    type MappingScope,
    type ScreenListKind,
  } from './button-map';

  /**
   * The button map of one remote (docs/API.md 7.6, docs/INPUT_MODEL.md): each key's press, long
   * press and double press per activity, device or key layer, and the long and double press of
   * an activity's screen buttons and favourites. Slot `b25` is the Bluetooth remote's map (6.7).
   */
  interface Props {
    params: RouteParams;
    http?: Pick<HubHttpClient, 'get' | 'post'>;
  }

  let { params, http = appHubHttp }: Props = $props();

  const slot = $derived(String(params['slot'] || '1'));
  const bluetooth = $derived(isBluetoothSlot(slot));

  let devices = $state<Device[]>([]);
  let activities = $state<Activity[]>([]);
  let slotConfig = $state<RemoteSlotConfig>({});
  let remoteMap = $state<RemoteSlotMap>({ activities: {}, devices: {}, layers: {} });

  let scope = $state<MappingScope>('activity');
  let activityId = $state('-1');
  let deviceId = $state('');
  let layer = $state('');

  let loading = $state(true);
  let saving = $state(false);
  let errorMsg = $state('');
  let statusMsg = $state('');

  /** The key in the editor: a key of the map, or a screen button or favourite of the activity. */
  let editing = $state<{
    title: string;
    binding: RemoteKeyBinding;
    key: string;
    item?: { kind: ScreenListKind; index: number };
  } | null>(null);

  const screenless = $derived(
    bluetooth ||
      Boolean(
        slotConfig.no_screen ||
        slotConfig.noScreen ||
        slotConfig.model === 'companion' ||
        slotConfig.model === 'smart_control',
      ),
  );
  const at = $derived<MapContext>({ scope, activityId, deviceId, layer });
  const layerNames = $derived(Object.keys(remoteMap.layers ?? {}));
  const keyMap = $derived(keyMapOf(remoteMap, at));
  const keyRows = $derived(
    remoteKeys(bluetooth, screenless).map((key) => ({ title: key, binding: keyMap[key] })),
  );
  const screenRows = (kind: ScreenListKind) =>
    screenListOf(remoteMap, at, kind, screenless).map((binding, index) => ({
      title: binding.label || binding.command || `#${index + 1}`,
      binding,
    }));

  /** Runs a call, then says what it did or why it failed. */
  async function run(call: () => Promise<unknown>, done?: string): Promise<void> {
    saving = true;
    errorMsg = '';
    statusMsg = '';
    try {
      await call();
      if (done) statusMsg = done;
    } catch (error) {
      errorMsg = errorMessage(error);
    } finally {
      saving = false;
    }
  }

  async function load(): Promise<void> {
    try {
      const [inventory, list, map, config] = await Promise.all([
        getInventory(http),
        http.get<ActivitiesResponse>('/api/activities'),
        getButtonMap(http, slot),
        // Only what a screen remote shows depends on it: a slot without one still has its map.
        bluetooth ? {} : getRemoteConfig(http, Number(slot)).catch(() => ({})),
      ]);
      devices = Array.isArray(inventory?.devices) ? inventory.devices : [];
      activities = Array.isArray(list?.activities) ? list.activities : [];
      remoteMap = map;
      slotConfig = config as RemoteSlotConfig;
      if (!deviceId && devices.length > 0) deviceId = String(devices[0]!.id);
      if (!layerNames.includes(layer)) layer = layerNames[0] ?? '';
    } catch (error) {
      errorMsg = errorMessage(error);
    } finally {
      loading = false;
    }
  }

  function createLayer(name: string): boolean {
    if (!isValidLayerName(name)) {
      errorMsg = t('remotes.layer_name_invalid');
      return false;
    }
    remoteMap = withLayer(remoteMap, name);
    layer = name;
    return true;
  }

  function deleteLayer(): void {
    if (!layer || !remoteMap.layers?.[layer]) return;
    remoteMap = withoutLayer(remoteMap, layer);
    layer = layerNames[0] ?? '';
  }

  function editKey(index: number): void {
    const { title, binding } = keyRows[index]!;
    editing = { title, key: title, binding: binding ? copyOf(binding) : {} };
  }

  function editScreenItem(kind: ScreenListKind, index: number): void {
    const { title, binding } = screenRows(kind)[index]!;
    editing = { title, key: title, binding: screenItemDraft(binding!), item: { kind, index } };
  }

  function apply(binding: RemoteKeyBinding): void {
    const { key, item } = editing!;
    remoteMap = item
      ? withScreenItem(remoteMap, activityId, item.kind, item.index, binding)
      : withBinding(remoteMap, at, key, binding);
    editing = null;
  }

  onMount(() => {
    void load();
  });
</script>

<div class="page" data-slot={slot}>
  <div class="header">
    <div>
      <h2>{bluetooth ? t('remotes.ble_slot_label') : t('remotes.slot_label', { slot })}</h2>
      <p class="muted">{t('remotes.title')}</p>
    </div>
    <div class="actions">
      <Button
        size="small"
        variant="tonal"
        loading={saving}
        onclick={() => void run(() => saveButtonMap(http, slot, remoteMap), t('remotes.map_saved'))}
      >
        {t('remotes.save_map')}
      </Button>
      {#if !bluetooth}
        <Button
          size="small"
          loading={saving}
          onclick={() => void run(() => pushRemoteConfig(http), t('remotes.config_pushed'))}
        >
          {t('remotes.push_config')}
        </Button>
      {/if}
    </div>
  </div>

  {#if errorMsg}
    <Banner tone="error" message={errorMsg} />
  {/if}
  {#if statusMsg}
    <Banner tone="info" message={statusMsg} />
  {/if}

  {#if loading}
    <p class="muted">{t('app.loading')}</p>
  {:else}
    <ButtonMapContext
      bind:scope
      bind:activityId
      bind:deviceId
      bind:layer
      activities={startableActivities(activities)}
      {devices}
      {layerNames}
      {screenless}
      {bluetooth}
      oncreatelayer={createLayer}
      ondeletelayer={deleteLayer}
    />
    <BindingList
      label={t('remotes.hard_keys_section')}
      rows={keyRows}
      {activities}
      markMultiPress
      onedit={editKey}
    />
    {#each [['screen_buttons', 'remotes.screen_buttons_section'], ['favorites', 'remotes.favorites_section']] as const as [kind, label] (kind)}
      {@const rows = screenRows(kind)}
      {#if rows.length > 0}
        <BindingList
          label={t(label)}
          {rows}
          {activities}
          onedit={(index) => editScreenItem(kind, index)}
        />
      {/if}
    {/each}
  {/if}
</div>

{#if editing}
  <BindingEditor
    title={editing.title}
    binding={editing.binding}
    screenItem={editing.item !== undefined}
    {scope}
    {bluetooth}
    {screenless}
    {devices}
    {activities}
    {layerNames}
    onapply={apply}
    onclose={() => (editing = null)}
  />
{/if}

<style>
  .page {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }

  .header {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
  }

  h2 {
    margin: 0;
    font-size: var(--size-title-lg, 1.25rem);
    font-weight: 600;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .muted {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body-sm);
  }
</style>
