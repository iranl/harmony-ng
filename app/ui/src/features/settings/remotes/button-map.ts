import { t } from '../../../lib/i18n/index.svelte';
import { commandOf } from '../../../lib/services/devices';
import type {
  Activity,
  Device,
  DeviceCommand,
  RemoteBindingAction,
  RemoteKeyBinding,
  RemoteSlotMap,
} from '../../../lib/services/types';
import { DOUBLE_PRESS_MS, LONG_PRESS_MS } from './remote-config';

/**
 * What the button map page edits (docs/API.md 7.6, docs/INPUT_MODEL.md): the binding of each key
 * per activity, device or key layer, with its long and double press. Pure functions; the
 * components keep the state.
 */

export type MappingScope = 'activity' | 'device' | 'layer';
export type StageKey = 'short' | 'longPress' | 'doublePress';
export type ScreenListKind = 'screen_buttons' | 'favorites';
export type ActionKind =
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
];
const GESTURE_KEYS = ['SwipeUp', 'SwipeDown', 'SwipeLeft', 'SwipeRight', 'Tap'];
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
];

/** The keys of the remote: the B25's own, else the Harmony keys, with gestures on a screen. */
export function remoteKeys(bluetooth: boolean, screenless: boolean): string[] {
  if (bluetooth) return B25_KEYS;
  return screenless ? HARD_KEYS : [...HARD_KEYS, ...GESTURE_KEYS];
}

/** The activity, device or layer whose bindings the page shows. */
export interface MapContext {
  scope: MappingScope;
  activityId: string;
  deviceId: string;
  layer: string;
}

export function keyMapOf(map: RemoteSlotMap, at: MapContext): Record<string, RemoteKeyBinding> {
  if (at.scope === 'device') return map.devices?.[at.deviceId] ?? {};
  if (at.scope === 'layer') return at.layer ? (map.layers?.[at.layer] ?? {}) : {};
  return (map.activities?.[at.activityId] ?? {}) as Record<string, RemoteKeyBinding>;
}

/** An activity's screen buttons or favourites, which only a screen remote shows. */
export function screenListOf(
  map: RemoteSlotMap,
  at: MapContext,
  kind: ScreenListKind,
  screenless: boolean,
): RemoteKeyBinding[] {
  if (at.scope !== 'activity' || screenless || at.activityId === '-1') return [];
  return map.activities?.[at.activityId]?.[kind] ?? [];
}

/** The activities a key can start: Off is not one. */
export function startableActivities(activities: readonly Activity[]): Activity[] {
  return activities.filter((a) => String(a.id) !== '-1' && a.name.toLowerCase() !== 'poweroff');
}

export function commandsOf(device: Device | null | undefined): DeviceCommand[] {
  return (device?.commands ?? []).map(commandOf);
}

export const deviceById = (devices: readonly Device[], id: string): Device | null =>
  devices.find((d) => String(d.id) === String(id)) ?? null;

/** The names the Hub takes for a layer (rf_keymap.c): not digits only. */
export function isValidLayerName(name: string): boolean {
  return /^[a-zA-Z0-9_-]{1,23}$/.test(name) && !/^\d+$/.test(name);
}

export function withLayer(map: RemoteSlotMap, name: string): RemoteSlotMap {
  const layers = { ...(map.layers ?? {}) };
  layers[name] ??= {};
  return { ...map, layers };
}

export function withoutLayer(map: RemoteSlotMap, name: string): RemoteSlotMap {
  const layers = { ...(map.layers ?? {}) };
  delete layers[name];
  return { ...map, layers };
}

const is = (a: RemoteBindingAction, kind: string) => a.action === kind || a.type === kind;

function describeAction(
  a: RemoteBindingAction | undefined,
  activities: readonly Activity[],
): string | null {
  if (!a || is(a, 'none')) return null;
  if (is(a, 'activity_start')) {
    const target = a.activityId ?? a.targetActivity ?? '';
    const found = activities.find((x) => String(x.id) === String(target));
    return `${t('remotes.action_activity_start')}: ${found?.name ?? target}`;
  }
  if (is(a, 'activity_stop')) return t('remotes.action_activity_stop');
  if (is(a, 'layer_toggle')) {
    return `${t('remotes.action_layer_toggle')}${a.layer ? ` (${a.layer})` : ''}`;
  }
  if (a.action === 'sleep_timer') return t('remotes.action_sleep_timer');
  if (is(a, 'help')) return t('remotes.action_help');
  if (a.command) return a.command;
  return a.action ?? a.type ?? null;
}

/** "Mute · Long press: Stop activity", or Unmapped. */
export function summarizeBinding(
  binding: RemoteKeyBinding | undefined,
  activities: readonly Activity[],
): string {
  if (!binding || typeof binding !== 'object') return t('remotes.unmapped');
  const short = describeAction(binding, activities);
  const long = describeAction(binding.longPress, activities);
  const double = describeAction(binding.doublePress, activities);
  const parts = [
    short,
    long && `${t('remotes.stage_long')}: ${long}`,
    double && `${t('remotes.stage_double')}: ${double}`,
  ].filter(Boolean);
  return parts.length ? parts.join(' · ') : t('remotes.unmapped');
}

/** A binding as plain data: the map is kept in reactive state. */
export const copyOf = <T>(value: T): T => JSON.parse(JSON.stringify(value)) as T;

/** The action of one stage of a binding; the short press is the binding itself. */
export function stageTarget(draft: RemoteKeyBinding, stage: StageKey): RemoteBindingAction | null {
  if (stage === 'longPress') return draft.longPress ?? null;
  if (stage === 'doublePress') return draft.doublePress ?? null;
  if (!draft.action && !draft.type && !draft.command && !draft.activityId && !draft.targetActivity)
    return null;
  return draft;
}

const NAMED_KINDS: ActionKind[] = [
  'activity_start',
  'activity_stop',
  'help',
  'layer_toggle',
  'script',
];

function actionKindOf(target: RemoteBindingAction | null): ActionKind {
  if (!target || is(target, 'none')) return 'none';
  if (target.action === 'sleep_timer') return 'sleep_timer';
  return NAMED_KINDS.find((kind) => is(target, kind)) ?? 'command';
}

/** The editor's fields for one stage. */
export interface ActionForm {
  action: ActionKind;
  deviceId: string;
  command: string;
  activityId: string;
  sleepMinutes: string;
  layer: string;
  layerOnDevice: string;
  layerOnCommand: string;
  layerOffDevice: string;
  layerOffCommand: string;
  confirm: boolean;
  longMs: string;
  doubleMs: string;
}

export function formFor(
  draft: RemoteKeyBinding,
  stage: StageKey,
  devices: readonly Device[],
  activities: readonly Activity[],
): ActionForm {
  const target = stageTarget(draft, stage);
  const deviceId = target?.deviceId ?? target?.targetDevice ?? String(devices[0]?.id ?? '');
  const device = deviceById(devices, deviceId) ?? devices[0];
  return {
    action: actionKindOf(target),
    deviceId,
    command: target?.command ?? commandsOf(device)[0]?.name ?? '',
    activityId:
      target?.activityId ??
      target?.targetActivity ??
      String(startableActivities(activities)[0]?.id ?? ''),
    sleepMinutes: target?.minutes !== undefined ? String(target.minutes) : '',
    layer: target?.layer ?? '',
    layerOnDevice: target?.on?.deviceId ?? '',
    layerOnCommand: target?.on?.command ?? '',
    layerOffDevice: target?.off?.deviceId ?? '',
    layerOffCommand: target?.off?.command ?? '',
    confirm: Boolean(draft.confirm),
    longMs: draft.longPressMs ? String(draft.longPressMs) : '',
    doubleMs: draft.doublePressMs ? String(draft.doublePressMs) : '',
  };
}

/** The action the form describes; the B25 map names its targets its own way. */
/**
 * The fixed value (docs/API.md 12.4) of `prev` when it still names `deviceId` and `command`:
 * an edit keeps it, a binding to another command drops it (it was that command's value).
 */
export function keptValue(
  prev:
    | { deviceId?: string; targetDevice?: string; command?: string; value?: number | string }
    | null
    | undefined,
  deviceId: string,
  command: string,
): { value?: number | string } {
  if (!prev || prev.value === undefined || prev.value === null) return {};
  const prevDevice = prev.deviceId ?? prev.targetDevice;
  return prevDevice === deviceId && prev.command === command ? { value: prev.value } : {};
}

export function buildAction(
  form: ActionForm,
  {
    bluetooth,
    devices,
    existing,
  }: {
    bluetooth: boolean;
    devices: readonly Device[];
    /** The stage's action before the edit: a script binding is kept as it is. */
    existing: RemoteBindingAction | null;
  },
): RemoteBindingAction | null {
  switch (form.action) {
    case 'command': {
      if (!form.deviceId || !form.command) return null;
      const device = deviceById(devices, form.deviceId) ?? devices[0];
      const command = commandsOf(device).find((c) => c.name === form.command);
      return {
        type: bluetooth ? 'device_cmd' : 'command',
        action: 'device_cmd',
        deviceId: form.deviceId,
        ...(bluetooth ? { targetDevice: form.deviceId } : {}),
        command: form.command,
        ...(command?.id !== undefined ? { commandId: String(command.id) } : {}),
        ...(command?.transport ? { transport: command.transport } : {}),
        ...(command?.plugin ? { plugin: command.plugin } : {}),
        ...keptValue(existing, form.deviceId, form.command),
      };
    }
    case 'activity_start':
      if (!form.activityId) return null;
      return {
        type: 'activity_start',
        action: 'activity_start',
        activityId: form.activityId,
        ...(bluetooth ? { targetActivity: form.activityId } : {}),
      };
    case 'activity_stop':
    case 'help':
      return { type: form.action, action: form.action };
    case 'sleep_timer':
      return {
        type: 'sleep_timer',
        action: 'sleep_timer',
        ...(form.sleepMinutes.trim() !== '' ? { minutes: Number(form.sleepMinutes) || 0 } : {}),
      };
    case 'layer_toggle':
      return {
        type: 'layer_toggle',
        action: 'layer_toggle',
        ...(form.layer ? { layer: form.layer } : {}),
        ...(form.layerOnDevice && form.layerOnCommand
          ? {
              on: {
                deviceId: form.layerOnDevice,
                command: form.layerOnCommand,
                ...keptValue(existing?.on, form.layerOnDevice, form.layerOnCommand),
              },
            }
          : {}),
        ...(form.layerOffDevice && form.layerOffCommand
          ? {
              off: {
                deviceId: form.layerOffDevice,
                command: form.layerOffCommand,
                ...keptValue(existing?.off, form.layerOffDevice, form.layerOffCommand),
              },
            }
          : {}),
      };
    case 'script':
      return existing ? { ...existing } : null;
    default:
      return null;
  }
}

const inRange = (value: number, { min, max }: { min: number; max: number }) =>
  value >= min && value <= max;

/**
 * The binding with one stage set to `built` (none when null) and the key's own timings from the
 * form; a short press keeps the long and double press it had.
 */
export function withStage(
  draft: RemoteKeyBinding,
  stage: StageKey,
  built: RemoteBindingAction | null,
  form: ActionForm,
  screenless: boolean,
): RemoteKeyBinding {
  let next: RemoteKeyBinding;
  if (stage === 'short') {
    const { longPress, doublePress } = draft;
    next = {
      ...(built ?? {}),
      ...(built && form.confirm && !screenless ? { confirm: true } : {}),
      ...(longPress ? { longPress } : {}),
      ...(doublePress ? { doublePress } : {}),
    };
  } else {
    next = { ...draft };
    if (built) next[stage] = built;
    else delete next[stage];
  }
  delete next.longPressMs;
  delete next.doublePressMs;
  const long = Number(form.longMs);
  const double = Number(form.doubleMs);
  if (inRange(long, LONG_PRESS_MS)) next.longPressMs = long;
  if (inRange(double, DOUBLE_PRESS_MS)) next.doublePressMs = double;
  return next;
}

/** A screen button or favourite keeps its own tap: the editor sets its long and double press. */
export function screenItemDraft(item: RemoteKeyBinding): RemoteKeyBinding {
  const { longPress, doublePress, longPressMs, doublePressMs } = copyOf(item);
  return {
    ...(longPress ? { longPress } : {}),
    ...(doublePress ? { doublePress } : {}),
    ...(longPressMs ? { longPressMs } : {}),
    ...(doublePressMs ? { doublePressMs } : {}),
  };
}

const MULTI_PRESS = ['longPress', 'doublePress', 'longPressMs', 'doublePressMs'] as const;

export function withScreenItem(
  map: RemoteSlotMap,
  activityId: string,
  kind: ScreenListKind,
  index: number,
  draft: RemoteKeyBinding,
): RemoteSlotMap {
  const activities = { ...(map.activities ?? {}) };
  const entry = { ...(activities[activityId] ?? {}) };
  const list = [...(entry[kind] ?? [])];
  const item: RemoteKeyBinding = { ...(list[index] ?? {}) };
  for (const field of MULTI_PRESS) {
    if (draft[field]) Object.assign(item, { [field]: draft[field] });
    else delete item[field];
  }
  list[index] = item;
  activities[activityId] = { ...entry, [kind]: list };
  return { ...map, activities };
}

/** The map with the key bound to `draft`, or unbound when the draft binds nothing. */
export function withBinding(
  map: RemoteSlotMap,
  at: MapContext,
  key: string,
  draft: RemoteKeyBinding,
): RemoteSlotMap {
  const empty =
    !draft.action &&
    !draft.type &&
    !draft.command &&
    !draft.activityId &&
    !draft.longPress &&
    !draft.doublePress;
  const set = <T extends Record<string, unknown>>(keys: T): T => {
    const next: Record<string, unknown> = { ...keys };
    if (empty) delete next[key];
    else next[key] = draft;
    return next as T;
  };
  if (at.scope === 'device') {
    const devices = { ...(map.devices ?? {}) };
    devices[at.deviceId] = set(devices[at.deviceId] ?? {});
    return { ...map, devices };
  }
  if (at.scope === 'layer') {
    const layers = { ...(map.layers ?? {}) };
    layers[at.layer] = set(layers[at.layer] ?? {});
    return { ...map, layers };
  }
  const activities = { ...(map.activities ?? {}) };
  activities[at.activityId] = set(activities[at.activityId] ?? {});
  return { ...map, activities };
}
