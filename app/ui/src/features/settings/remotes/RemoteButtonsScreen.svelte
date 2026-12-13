<script lang="ts">
  import { onMount } from 'svelte';
  import Badge from '../../../lib/components/Badge.svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SegmentedTabs, { type SegmentItem } from '../../../lib/components/SegmentedTabs.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { RouteParams } from '../../../lib/router/match';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type {
    ActivitiesResponse,
    Activity,
    Device,
    DeviceCommand,
    Inventory,
    RemoteBindingAction,
    RemoteKeyBinding,
    RemoteSlotConfig,
    RemoteSlotMap,
  } from '../../../lib/services/types';

  interface Props {
    params: RouteParams;
    http?: HubHttpClient;
  }

  let { params, http = appHubHttp }: Props = $props();

  type MappingScope = 'activity' | 'device' | 'layer';
  type StageKey = 'short' | 'longPress' | 'doublePress';
  type ActionKind =
    | 'none'
    | 'command'
    | 'activity_start'
    | 'activity_stop'
    | 'help'
    | 'sleep_timer'
    | 'layer_toggle'
    | 'script';

  const HARD_KEYS = [
    'PowerOffActivity',
    'WatchTVActivity',
    'MovieActivity',
    'MusicActivity',
    'VolumeUp',
    'VolumeDown',
    'VolumeMute',
    'ChannelUp',
    'ChannelDown',
    'DirectionUp',
    'DirectionDown',
    'DirectionLeft',
    'DirectionRight',
    'Select',
    'Back',
    'Exit',
    'Menu',
    'Guide',
    'Info',
    'Play',
    'Pause',
    'Stop',
    'Rewind',
    'FastForward',
    'Record',
    'Red',
    'Green',
    'Yellow',
    'Blue',
  ] as const;

  const GESTURE_KEYS = ['SwipeUp', 'SwipeDown', 'SwipeLeft', 'SwipeRight', 'Tap'] as const;

  const B25_KEYS = [
    'power',
    'back',
    'home',
    'live_tv',
    'up',
    'down',
    'left',
    'right',
    'ok',
    'vol_up',
    'vol_down',
    'mute',
    'ch_up',
    'ch_down',
    'youtube',
    'netflix',
    'prime_video',
    'google_play',
  ] as const;

  const slot = $derived(String(params['slot'] || '1'));
  const isBle = $derived(slot.toLowerCase() === 'b25' || slot.toLowerCase() === 'ble');

  let devices = $state<Device[]>([]);
  let activities = $state<Activity[]>([]);
  let slotConfig = $state<RemoteSlotConfig>({});
  let remoteMap = $state<RemoteSlotMap>({ activities: {}, devices: {}, layers: {} });

  let keyAckEnabled = $state(false);
  let longPressMs = $state('500');
  let doublePressMs = $state('280');

  let scope = $state<MappingScope>('activity');
  let selectedActivityId = $state('-1');
  let selectedDeviceId = $state('');
  let selectedLayer = $state('');
  let newLayerName = $state('');

  let loading = $state(true);
  let saving = $state(false);
  let errorMsg = $state('');
  let statusMsg = $state('');

  // Key / button stage editor sheet
  let editorOpen = $state(false);
  let editKeyName = $state('');
  let editScreenListKind = $state<'screen_buttons' | 'favorites' | null>(null);
  let editScreenIndex = $state(-1);
  let stage = $state<StageKey>('short');
  let draft = $state<RemoteKeyBinding>({});

  // Working fields for current stage
  let formAction = $state<ActionKind>('none');
  let formDevId = $state('');
  let formCmdName = $state('');
  let formActId = $state('');
  let formSleepMinutes = $state('');
  let formLayer = $state('');
  let formLayerOnDev = $state('');
  let formLayerOnCmd = $state('');
  let formLayerOffDev = $state('');
  let formLayerOffCmd = $state('');
  let formConfirm = $state(false);
  let formLongMs = $state('');
  let formDoubleMs = $state('');

  const isScreenless = $derived(
    isBle ||
      Boolean(
        slotConfig.no_screen ||
        slotConfig.noScreen ||
        slotConfig.model === 'companion' ||
        slotConfig.model === 'smart_control',
      ),
  );

  const scopeSegments = $derived<SegmentItem[]>([
    { id: 'activity', label: t('remotes.scope_activity') },
    { id: 'device', label: t('remotes.scope_device'), disabled: isScreenless },
    { id: 'layer', label: t('remotes.scope_layer'), disabled: isBle },
  ]);

  const stageSegments = $derived<SegmentItem[]>([
    ...(editScreenListKind ? [] : [{ id: 'short', label: t('remotes.stage_short') }]),
    { id: 'longPress', label: t('remotes.stage_long') },
    { id: 'doublePress', label: t('remotes.stage_double') },
  ]);

  const layerNames = $derived(Object.keys(remoteMap.layers ?? {}));

  const nonOffActivities = $derived(
    activities.filter((a) => String(a.id) !== '-1' && a.name.toLowerCase() !== 'poweroff'),
  );

  const formDevice = $derived(
    devices.find((d) => String(d.id) === String(formDevId)) ?? devices[0] ?? null,
  );
  const formLayerOnDeviceObj = $derived(
    devices.find((d) => String(d.id) === String(formLayerOnDev)) ?? null,
  );
  const formLayerOffDeviceObj = $derived(
    devices.find((d) => String(d.id) === String(formLayerOffDev)) ?? null,
  );

  function cmdListOf(dev: Device | null): DeviceCommand[] {
    return (dev?.commands ?? []).map((c) => (typeof c === 'string' ? { name: c } : c));
  }

  function currentKeyMap(): Record<string, RemoteKeyBinding> {
    if (scope === 'device') {
      return remoteMap.devices?.[selectedDeviceId] ?? {};
    }
    if (scope === 'layer') {
      return selectedLayer ? (remoteMap.layers?.[selectedLayer] ?? {}) : {};
    }
    return (remoteMap.activities?.[selectedActivityId] ?? {}) as Record<string, RemoteKeyBinding>;
  }

  const displayedHardKeys = $derived(
    isBle ? [...B25_KEYS] : isScreenless ? [...HARD_KEYS] : [...HARD_KEYS, ...GESTURE_KEYS],
  );

  const currentScreenButtons = $derived<RemoteKeyBinding[]>(
    scope === 'activity' && !isScreenless && selectedActivityId !== '-1'
      ? (remoteMap.activities?.[selectedActivityId]?.screen_buttons ?? [])
      : [],
  );

  const currentFavorites = $derived<RemoteKeyBinding[]>(
    scope === 'activity' && !isScreenless && selectedActivityId !== '-1'
      ? (remoteMap.activities?.[selectedActivityId]?.favorites ?? [])
      : [],
  );

  function summarizeBinding(b: RemoteKeyBinding | undefined): string {
    if (!b || typeof b !== 'object') return t('remotes.unmapped');
    const parts: string[] = [];
    const describeAction = (a: RemoteBindingAction | undefined): string | null => {
      if (!a || a.action === 'none' || a.type === 'none') return null;
      if (a.action === 'activity_start' || a.type === 'activity_start') {
        const tgt = a.activityId ?? a.targetActivity ?? '';
        const found = activities.find((x) => String(x.id) === String(tgt));
        return `${t('remotes.action_activity_start')}: ${found?.name ?? tgt}`;
      }
      if (a.action === 'activity_stop' || a.type === 'activity_stop')
        return t('remotes.action_activity_stop');
      if (a.action === 'layer_toggle' || a.type === 'layer_toggle')
        return `${t('remotes.action_layer_toggle')}${a.layer ? ` (${a.layer})` : ''}`;
      if (a.action === 'sleep_timer') return t('remotes.action_sleep_timer');
      if (a.action === 'help' || a.type === 'help') return t('remotes.action_help');
      if (a.command) return a.command;
      return a.action ?? a.type ?? null;
    };
    const s = describeAction(b);
    if (s) parts.push(s);
    const l = describeAction(b.longPress);
    if (l) parts.push(`${t('remotes.stage_long')}: ${l}`);
    const d = describeAction(b.doublePress);
    if (d) parts.push(`${t('remotes.stage_double')}: ${d}`);
    return parts.length ? parts.join(' · ') : t('remotes.unmapped');
  }

  async function load(): Promise<void> {
    loading = true;
    errorMsg = '';
    try {
      const [inv, acts] = await Promise.all([
        http.get<Inventory>('/api/inventory'),
        http.get<ActivitiesResponse>('/api/activities'),
      ]);
      devices = Array.isArray(inv?.devices) ? inv.devices : [];
      activities = Array.isArray(acts?.activities) ? acts.activities : [];
      if (!selectedDeviceId && devices.length > 0) selectedDeviceId = String(devices[0].id);

      if (isBle) {
        const m = await http.get<RemoteSlotMap>('/api/remote/mappings');
        remoteMap = {
          ...(m ?? {}),
          activities: m?.activities ?? {},
          devices: m?.devices ?? {},
          layers: m?.layers ?? {},
        };
      } else {
        const [cfg, m] = await Promise.all([
          http
            .get<RemoteSlotConfig>(`/api/rf/remote-config?slot=${encodeURIComponent(slot)}`)
            .catch(() => ({}) as RemoteSlotConfig),
          http.get<RemoteSlotMap>(`/api/rf-mapping?slot=${encodeURIComponent(slot)}`),
        ]);
        slotConfig = cfg ?? {};
        keyAckEnabled = Boolean(slotConfig.keyAckEnabled ?? slotConfig.key_ack);
        const lp = Number(slotConfig.longPressMs ?? slotConfig.long_press_ms ?? 500);
        longPressMs = String(lp >= 200 && lp <= 2000 ? lp : 500);
        const dp = Number(slotConfig.doublePressMs ?? slotConfig.double_press_ms ?? 280);
        doublePressMs = String(dp >= 150 && dp <= 800 ? dp : 280);
        remoteMap = {
          ...(m ?? {}),
          activities: m?.activities ?? {},
          devices: m?.devices ?? {},
          layers: m?.layers ?? {},
        };
        const names = Object.keys(remoteMap.layers ?? {});
        if (!selectedLayer || !names.includes(selectedLayer)) selectedLayer = names[0] ?? '';
      }
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    } finally {
      loading = false;
    }
  }

  async function saveSlotSettings(): Promise<void> {
    if (isBle) return;
    saving = true;
    errorMsg = '';
    statusMsg = '';
    const lp = Math.max(200, Math.min(2000, Number(longPressMs) || 500));
    const dp = Math.max(150, Math.min(800, Number(doublePressMs) || 280));
    try {
      await http.request(`/api/rf/remote-config?slot=${encodeURIComponent(slot)}`, {
        method: 'POST',
        body: {
          ...slotConfig,
          slot: Number(slot) || 1,
          keyAckEnabled,
          longPressMs: lp,
          doublePressMs: dp,
        },
      });
      longPressMs = String(lp);
      doublePressMs = String(dp);
      statusMsg = t('remotes.settings_saved');
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    } finally {
      saving = false;
    }
  }

  function isValidLayerName(name: string): boolean {
    return /^[a-zA-Z0-9_-]{1,23}$/.test(name) && !/^\d+$/.test(name);
  }

  function createLayer(): void {
    const name = newLayerName.trim();
    if (!name) return;
    if (!isValidLayerName(name)) {
      errorMsg = 'Layer name must be 1-23 chars (letters, digits, _, -) and not digits only.';
      return;
    }
    const layers = { ...(remoteMap.layers ?? {}) };
    if (!layers[name]) layers[name] = {};
    remoteMap = { ...remoteMap, layers };
    selectedLayer = name;
    newLayerName = '';
  }

  function deleteCurrentLayer(): void {
    if (!selectedLayer || !remoteMap.layers?.[selectedLayer]) return;
    const layers = { ...remoteMap.layers };
    delete layers[selectedLayer];
    remoteMap = { ...remoteMap, layers };
    selectedLayer = Object.keys(layers)[0] ?? '';
  }

  function stageTarget(d: RemoteKeyBinding, st: StageKey): RemoteBindingAction | null {
    if (st === 'longPress') return d.longPress ?? null;
    if (st === 'doublePress') return d.doublePress ?? null;
    if (!d.action && !d.type && !d.command && !d.activityId && !d.targetActivity) return null;
    return d;
  }

  function syncFormFromStage(st: StageKey): void {
    const target = stageTarget(draft, st);
    if (!target || target.type === 'none' || target.action === 'none') {
      formAction = 'none';
    } else if (target.action === 'activity_start' || target.type === 'activity_start') {
      formAction = 'activity_start';
    } else if (target.action === 'activity_stop' || target.type === 'activity_stop') {
      formAction = 'activity_stop';
    } else if (target.action === 'help' || target.type === 'help') {
      formAction = 'help';
    } else if (target.action === 'sleep_timer') {
      formAction = 'sleep_timer';
    } else if (target.action === 'layer_toggle' || target.type === 'layer_toggle') {
      formAction = 'layer_toggle';
    } else if (target.action === 'script' || target.type === 'script') {
      formAction = 'script';
    } else {
      formAction = 'command';
    }
    const devId =
      target?.deviceId ?? target?.targetDevice ?? (devices[0] ? String(devices[0].id) : '');
    formDevId = devId;
    const devObj = devices.find((d) => String(d.id) === String(devId)) ?? devices[0] ?? null;
    const cmds = cmdListOf(devObj);
    formCmdName = target?.command ?? cmds[0]?.name ?? '';
    formActId =
      target?.activityId ??
      target?.targetActivity ??
      (nonOffActivities[0] ? String(nonOffActivities[0].id) : '');
    formSleepMinutes = target?.minutes !== undefined ? String(target.minutes) : '';
    formLayer = target?.layer ?? '';
    formLayerOnDev = target?.on?.deviceId ?? '';
    formLayerOnCmd = target?.on?.command ?? '';
    formLayerOffDev = target?.off?.deviceId ?? '';
    formLayerOffCmd = target?.off?.command ?? '';
    formConfirm = Boolean(draft.confirm);
    formLongMs = draft.longPressMs ? String(draft.longPressMs) : '';
    formDoubleMs = draft.doublePressMs ? String(draft.doublePressMs) : '';
  }

  function stashStageForm(): void {
    let built: RemoteBindingAction | null = null;
    if (formAction === 'command' && formDevId && formCmdName) {
      const cmdObj = cmdListOf(formDevice).find((c) => c.name === formCmdName);
      built = {
        type: isBle ? 'device_cmd' : 'command',
        action: 'device_cmd',
        deviceId: formDevId,
        ...(isBle ? { targetDevice: formDevId } : {}),
        command: formCmdName,
        ...(cmdObj?.id !== undefined ? { commandId: String(cmdObj.id) } : {}),
        ...(cmdObj?.transport ? { transport: cmdObj.transport } : {}),
        ...(cmdObj?.plugin ? { plugin: cmdObj.plugin } : {}),
      };
    } else if (formAction === 'activity_start' && formActId) {
      built = {
        type: 'activity_start',
        action: 'activity_start',
        activityId: formActId,
        ...(isBle ? { targetActivity: formActId } : {}),
      };
    } else if (formAction === 'activity_stop') {
      built = { type: 'activity_stop', action: 'activity_stop' };
    } else if (formAction === 'help') {
      built = { type: 'help', action: 'help' };
    } else if (formAction === 'sleep_timer') {
      built = {
        type: 'sleep_timer',
        action: 'sleep_timer',
        ...(formSleepMinutes.trim() !== '' ? { minutes: Number(formSleepMinutes) || 0 } : {}),
      };
    } else if (formAction === 'layer_toggle') {
      built = {
        type: 'layer_toggle',
        action: 'layer_toggle',
        ...(formLayer ? { layer: formLayer } : {}),
        ...(formLayerOnDev && formLayerOnCmd
          ? { on: { deviceId: formLayerOnDev, command: formLayerOnCmd } }
          : {}),
        ...(formLayerOffDev && formLayerOffCmd
          ? { off: { deviceId: formLayerOffDev, command: formLayerOffCmd } }
          : {}),
      };
    } else if (formAction === 'script') {
      const existing = stageTarget(draft, stage);
      if (existing) built = { ...existing };
    }

    const next: RemoteKeyBinding = { ...draft };
    if (stage === 'short') {
      const preserved = {
        ...(next.longPress ? { longPress: next.longPress } : {}),
        ...(next.doublePress ? { doublePress: next.doublePress } : {}),
        ...(next.longPressMs ? { longPressMs: next.longPressMs } : {}),
        ...(next.doublePressMs ? { doublePressMs: next.doublePressMs } : {}),
      };
      draft = built
        ? { ...built, ...(formConfirm && !isScreenless ? { confirm: true } : {}), ...preserved }
        : { ...preserved };
    } else if (stage === 'longPress') {
      if (built) next.longPress = built;
      else delete next.longPress;
      draft = next;
    } else {
      if (built) next.doublePress = built;
      else delete next.doublePress;
      draft = next;
    }

    const lp = Number(formLongMs);
    const dp = Number(formDoubleMs);
    if (lp >= 200 && lp <= 2000) draft = { ...draft, longPressMs: lp };
    else {
      const copy = { ...draft };
      delete copy.longPressMs;
      draft = copy;
    }
    if (dp >= 150 && dp <= 800) draft = { ...draft, doublePressMs: dp };
    else {
      const copy = { ...draft };
      delete copy.doublePressMs;
      draft = copy;
    }
  }

  function openKeyEditor(keyName: string): void {
    editScreenListKind = null;
    editScreenIndex = -1;
    editKeyName = keyName;
    const existing = currentKeyMap()[keyName];
    draft = existing && typeof existing === 'object' ? JSON.parse(JSON.stringify(existing)) : {};
    stage = 'short';
    syncFormFromStage('short');
    editorOpen = true;
  }

  function openScreenBtnEditor(
    kind: 'screen_buttons' | 'favorites',
    idx: number,
    item: RemoteKeyBinding,
  ): void {
    editScreenListKind = kind;
    editScreenIndex = idx;
    editKeyName = item.label ?? item.command ?? `#${idx + 1}`;
    draft = {
      ...(item.longPress ? { longPress: JSON.parse(JSON.stringify(item.longPress)) } : {}),
      ...(item.doublePress ? { doublePress: JSON.parse(JSON.stringify(item.doublePress)) } : {}),
      ...(item.longPressMs ? { longPressMs: item.longPressMs } : {}),
      ...(item.doublePressMs ? { doublePressMs: item.doublePressMs } : {}),
    };
    stage = 'longPress';
    syncFormFromStage('longPress');
    editorOpen = true;
  }

  function selectStage(nextId: string): void {
    const next = nextId as StageKey;
    if (editScreenListKind && next === 'short') return;
    stashStageForm();
    stage = next;
    syncFormFromStage(next);
  }

  function applyEditor(): void {
    stashStageForm();
    if (editScreenListKind && editScreenIndex >= 0) {
      const acts = { ...(remoteMap.activities ?? {}) };
      const actEntry = { ...(acts[selectedActivityId] ?? {}) };
      const list = [...(actEntry[editScreenListKind] ?? [])];
      const item = { ...(list[editScreenIndex] ?? {}) };
      if (draft.longPress) item.longPress = draft.longPress;
      else delete item.longPress;
      if (draft.doublePress) item.doublePress = draft.doublePress;
      else delete item.doublePress;
      if (draft.longPressMs) item.longPressMs = draft.longPressMs;
      else delete item.longPressMs;
      if (draft.doublePressMs) item.doublePressMs = draft.doublePressMs;
      else delete item.doublePressMs;
      list[editScreenIndex] = item;
      actEntry[editScreenListKind] = list;
      acts[selectedActivityId] = actEntry;
      remoteMap = { ...remoteMap, activities: acts };
      editorOpen = false;
      return;
    }

    const empty =
      !draft.action &&
      !draft.type &&
      !draft.command &&
      !draft.activityId &&
      !draft.longPress &&
      !draft.doublePress;

    if (scope === 'device') {
      const devs = { ...(remoteMap.devices ?? {}) };
      const dm = { ...(devs[selectedDeviceId] ?? {}) };
      if (empty) delete dm[editKeyName];
      else dm[editKeyName] = draft;
      devs[selectedDeviceId] = dm;
      remoteMap = { ...remoteMap, devices: devs };
    } else if (scope === 'layer') {
      const layers = { ...(remoteMap.layers ?? {}) };
      const lm = { ...(layers[selectedLayer] ?? {}) };
      if (empty) delete lm[editKeyName];
      else lm[editKeyName] = draft;
      layers[selectedLayer] = lm;
      remoteMap = { ...remoteMap, layers };
    } else {
      const acts = { ...(remoteMap.activities ?? {}) };
      const am = { ...(acts[selectedActivityId] ?? {}) };
      if (empty) delete am[editKeyName];
      else am[editKeyName] = draft;
      acts[selectedActivityId] = am;
      remoteMap = { ...remoteMap, activities: acts };
    }
    editorOpen = false;
  }

  async function saveMapToHub(): Promise<void> {
    saving = true;
    errorMsg = '';
    statusMsg = '';
    try {
      if (isBle) {
        await http.request('/api/remote/mappings', { method: 'POST', body: remoteMap });
      } else {
        await http.request(`/api/rf-mapping?slot=${encodeURIComponent(slot)}`, {
          method: 'POST',
          body: remoteMap,
        });
      }
      statusMsg = t('remotes.map_saved');
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    } finally {
      saving = false;
    }
  }

  async function pushToRemote(): Promise<void> {
    if (isBle) return;
    saving = true;
    errorMsg = '';
    statusMsg = '';
    try {
      await http.request(`/api/rf/push-config?slot=${encodeURIComponent(slot)}`, {
        method: 'POST',
      });
      statusMsg = t('remotes.config_pushed');
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    } finally {
      saving = false;
    }
  }

  onMount(() => {
    void load();
  });
</script>

<div class="remote-settings-page" data-slot={slot}>
  <div class="subpage-header">
    <div>
      <h2 class="subhead">
        {isBle ? t('remotes.ble_slot_label') : t('remotes.slot_label', { slot })}
      </h2>
      <p class="muted">{t('remotes.title')}</p>
    </div>
    <div class="header-actions">
      <Button size="small" variant="tonal" loading={saving} onclick={() => void saveMapToHub()}>
        {t('remotes.save_map')}
      </Button>
      {#if !isBle}
        <Button size="small" loading={saving} onclick={() => void pushToRemote()}>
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
    {#if !isBle}
      <section class="panel-section">
        <SectionLabel label={t('remotes.input_settings')} />
        <ListGroup label={t('remotes.input_settings')}>
          <SwitchRow
            label={t('remotes.key_ack_label')}
            description={t('remotes.key_ack_desc')}
            bind:checked={keyAckEnabled}
          />
        </ListGroup>
        <div class="timing-grid">
          <TextField
            type="number"
            label={t('remotes.long_press_ms')}
            min={200}
            max={2000}
            step={50}
            bind:value={longPressMs}
          />
          <TextField
            type="number"
            label={t('remotes.double_press_ms')}
            min={150}
            max={800}
            step={20}
            bind:value={doublePressMs}
          />
        </div>
        <div>
          <Button
            size="small"
            variant="outlined"
            loading={saving}
            onclick={() => void saveSlotSettings()}
          >
            {t('remotes.save_settings')}
          </Button>
        </div>
      </section>
    {/if}

    <section class="panel-section">
      <SectionLabel label={t('remotes.scope_label')} />
      <SegmentedTabs
        label={t('remotes.scope_label')}
        segments={scopeSegments}
        selected={scope}
        onselect={(id) => (scope = id as MappingScope)}
      />

      {#if scope === 'activity'}
        <label class="field-label">
          <span>{t('remotes.context_activity')}</span>
          <select class="select-input" bind:value={selectedActivityId}>
            <option value="-1">{t('remotes.off_idle')}</option>
            {#each nonOffActivities as act (act.id)}
              <option value={String(act.id)}>{act.name}</option>
            {/each}
          </select>
        </label>
      {:else if scope === 'device'}
        <label class="field-label">
          <span>{t('remotes.context_device')}</span>
          <select class="select-input" bind:value={selectedDeviceId}>
            {#each devices as dev (dev.id)}
              <option value={String(dev.id)}>{dev.name}</option>
            {/each}
          </select>
        </label>
      {:else}
        <div class="layer-controls">
          <label class="field-label" style="flex: 1;">
            <span>{t('remotes.context_layer')}</span>
            <select class="select-input" bind:value={selectedLayer}>
              {#if layerNames.length === 0}
                <option value="">{t('remotes.no_layers')}</option>
              {:else}
                {#each layerNames as ln (ln)}
                  <option value={ln}>{ln}</option>
                {/each}
              {/if}
            </select>
          </label>
          {#if selectedLayer}
            <Button size="small" variant="outlined" onclick={deleteCurrentLayer}>
              {t('remotes.delete_layer')}
            </Button>
          {/if}
        </div>
        <div class="layer-create-row">
          <TextField
            label={t('remotes.new_layer')}
            placeholder={t('remotes.layer_name_prompt')}
            bind:value={newLayerName}
          />
          <Button size="small" variant="tonal" onclick={createLayer}>
            {t('remotes.create_layer')}
          </Button>
        </div>
      {/if}
    </section>

    <section class="panel-section">
      <SectionLabel label={t('remotes.hard_keys_section')} />
      <ListGroup label={t('remotes.hard_keys_section')}>
        {#each displayedHardKeys as kName (kName)}
          {@const b = currentKeyMap()[kName]}
          <ListRow
            title={kName}
            subtitle={summarizeBinding(b)}
            chevron
            onclick={() => openKeyEditor(kName)}
          >
            {#snippet trailing()}
              {#if b?.longPress || b?.doublePress}
                <Badge label={t('remotes.multi_badge')} />
              {/if}
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>
    </section>

    {#if currentScreenButtons.length > 0}
      <section class="panel-section">
        <SectionLabel label={t('remotes.screen_buttons_section')} />
        <ListGroup label={t('remotes.screen_buttons_section')}>
          {#each currentScreenButtons as sbtn, idx (idx)}
            <ListRow
              title={sbtn.label || sbtn.command || `#${idx + 1}`}
              subtitle={summarizeBinding(sbtn)}
              chevron
              onclick={() => openScreenBtnEditor('screen_buttons', idx, sbtn)}
            />
          {/each}
        </ListGroup>
      </section>
    {/if}

    {#if currentFavorites.length > 0}
      <section class="panel-section">
        <SectionLabel label={t('remotes.favorites_section')} />
        <ListGroup label={t('remotes.favorites_section')}>
          {#each currentFavorites as fav, idx (idx)}
            <ListRow
              title={fav.label || fav.command || `#${idx + 1}`}
              subtitle={summarizeBinding(fav)}
              chevron
              onclick={() => openScreenBtnEditor('favorites', idx, fav)}
            />
          {/each}
        </ListGroup>
      </section>
    {/if}
  {/if}

  <Sheet
    open={editorOpen}
    title={`${t('remotes.edit_key')}: ${editKeyName}`}
    closeLabel={t('actions.close')}
    onclose={() => (editorOpen = false)}
  >
    <div class="sheet-stack">
      <SegmentedTabs
        label={t('remotes.edit_key')}
        segments={stageSegments}
        selected={stage}
        onselect={selectStage}
      />

      <label class="field-label">
        <span>{t('remotes.action_type')}</span>
        <select class="select-input" bind:value={formAction}>
          <option value="none">{t('remotes.action_none')}</option>
          <option value="command">{t('remotes.action_command')}</option>
          {#if scope !== 'device'}
            <option value="activity_start">{t('remotes.action_activity_start')}</option>
            <option value="activity_stop">{t('remotes.action_activity_stop')}</option>
            {#if !isBle && !editScreenListKind}
              <option value="help">{t('remotes.action_help')}</option>
              <option value="sleep_timer">{t('remotes.action_sleep_timer')}</option>
              <option value="layer_toggle">{t('remotes.action_layer_toggle')}</option>
            {/if}
          {/if}
          {#if formAction === 'script'}
            <option value="script">Script</option>
          {/if}
        </select>
      </label>

      {#if formAction === 'command'}
        <label class="field-label">
          <span>{t('remotes.target_device')}</span>
          <select
            class="select-input"
            bind:value={formDevId}
            onchange={() => {
              const first = cmdListOf(formDevice)[0];
              formCmdName = first?.name ?? '';
            }}
          >
            {#each devices as dev (dev.id)}
              <option value={String(dev.id)}>{dev.name}</option>
            {/each}
          </select>
        </label>

        <label class="field-label">
          <span>{t('remotes.target_command')}</span>
          <select class="select-input" bind:value={formCmdName}>
            {#each cmdListOf(formDevice) as c (c.id ?? `${c.transport ?? ''}:${c.name}`)}
              <option value={c.name}>
                {c.transport ? `${c.name} [${c.transport.toUpperCase()}]` : c.name}
              </option>
            {/each}
          </select>
        </label>
      {:else if formAction === 'activity_start'}
        <label class="field-label">
          <span>{t('remotes.target_activity')}</span>
          <select class="select-input" bind:value={formActId}>
            {#each nonOffActivities as act (act.id)}
              <option value={String(act.id)}>{act.name}</option>
            {/each}
          </select>
        </label>
      {:else if formAction === 'sleep_timer'}
        <TextField
          type="number"
          label={t('remotes.sleep_minutes')}
          min={0}
          max={240}
          bind:value={formSleepMinutes}
        />
      {:else if formAction === 'layer_toggle'}
        <label class="field-label">
          <span>{t('remotes.target_layer')}</span>
          <select class="select-input" bind:value={formLayer}>
            <option value="">{t('remotes.default_layer_opt')}</option>
            {#each layerNames as ln (ln)}
              <option value={ln}>{ln}</option>
            {/each}
          </select>
        </label>

        <label class="field-label">
          <span>{t('remotes.layer_on_cmd')}</span>
          <select
            class="select-input"
            bind:value={formLayerOnDev}
            onchange={() => {
              const dev = devices.find((d) => String(d.id) === String(formLayerOnDev)) ?? null;
              formLayerOnCmd = cmdListOf(dev)[0]?.name ?? '';
            }}
          >
            <option value="">{t('remotes.action_none')}</option>
            {#each devices as dev (dev.id)}
              <option value={String(dev.id)}>{dev.name}</option>
            {/each}
          </select>
        </label>
        {#if formLayerOnDev}
          <select class="select-input" bind:value={formLayerOnCmd}>
            {#each cmdListOf(formLayerOnDeviceObj) as c (c.id ?? c.name)}
              <option value={c.name}>{c.name}</option>
            {/each}
          </select>
        {/if}

        <label class="field-label">
          <span>{t('remotes.layer_off_cmd')}</span>
          <select
            class="select-input"
            bind:value={formLayerOffDev}
            onchange={() => {
              const dev = devices.find((d) => String(d.id) === String(formLayerOffDev)) ?? null;
              formLayerOffCmd = cmdListOf(dev)[0]?.name ?? '';
            }}
          >
            <option value="">{t('remotes.action_none')}</option>
            {#each devices as dev (dev.id)}
              <option value={String(dev.id)}>{dev.name}</option>
            {/each}
          </select>
        </label>
        {#if formLayerOffDev}
          <select class="select-input" bind:value={formLayerOffCmd}>
            {#each cmdListOf(formLayerOffDeviceObj) as c (c.id ?? c.name)}
              <option value={c.name}>{c.name}</option>
            {/each}
          </select>
        {/if}
      {/if}

      {#if stage === 'short' && !isScreenless && !editScreenListKind}
        <SwitchRow label={t('remotes.confirm_press')} bind:checked={formConfirm} />
      {/if}

      {#if stage !== 'short'}
        <div class="timing-grid">
          <TextField
            type="number"
            label={t('remotes.long_press_ms')}
            min={200}
            max={2000}
            step={50}
            bind:value={formLongMs}
          />
          <TextField
            type="number"
            label={t('remotes.double_press_ms')}
            min={150}
            max={800}
            step={20}
            bind:value={formDoubleMs}
          />
        </div>
      {/if}

      <div class="sheet-footer">
        <Button variant="outlined" onclick={() => (editorOpen = false)}>
          {t('actions.cancel')}
        </Button>
        <Button onclick={applyEditor}>{t('actions.save')}</Button>
      </div>
    </div>
  </Sheet>
</div>

<style>
  .remote-settings-page {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }
  .subpage-header {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    flex-wrap: wrap;
  }
  .subhead {
    margin: 0;
    font-size: var(--size-title-lg, 1.25rem);
    font-weight: 600;
  }
  .header-actions {
    display: flex;
    gap: var(--space-2);
    flex-wrap: wrap;
  }
  .panel-section {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }
  .timing-grid {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(180px, 1fr));
    gap: var(--space-3);
  }
  .layer-controls,
  .layer-create-row {
    display: flex;
    align-items: flex-end;
    gap: var(--space-2);
    flex-wrap: wrap;
  }
  .sheet-stack {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
  .sheet-footer {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
  }
  .field-label {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    font-size: var(--size-label);
    color: var(--text-variant);
  }
  .select-input {
    min-height: 40px;
    padding: 0 var(--space-3);
    border: 1px solid var(--divider);
    border-radius: var(--radius-sm);
    background: var(--surface);
    color: var(--text);
    font: inherit;
  }
  .muted {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body-sm);
  }
</style>
