import { t } from '../../../lib/i18n/index.svelte';
import { commandIndex, commandOf, commandSlot } from '../../../lib/services/devices';
import type {
  Activity,
  Device,
  DeviceCommand,
  RemoteBindingAction,
  RemoteKeyBinding,
  RemoteSlotMap,
} from '../../../lib/services/types';
import {
  bindingValueSpec,
  boundText,
  boundValue,
  firstOffered,
  nameWithStep,
  type FixedValue,
} from '../../devices/ha-value';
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

/** The activity, device or layer whose bindings the page shows. */
export interface MapContext {
  scope: MappingScope;
  activityId: string;
  deviceId: string;
  layer: string;
}

// http_api_remotes.c drops these activity fields and all device maps on screenless copies.
const screenOnly = new Set([
  'screen_buttons',
  'favorites',
  'favoritesEnabled',
  'favoritesIconOnly',
  'numpadFirst',
  'startPage',
  'deviceOrder',
  'navKeys',
  'SwipeUp',
  'SwipeDown',
  'SwipeLeft',
  'SwipeRight',
  'Tap',
  'icon',
]);

/** Sync only confirms delivery. A slot can have no keys even after a successful sync.
 * Keep unfamiliar fields out of the empty-map prompt. A device order or navigation keys bind no
 * key: a map with only those still asks to be set up. */
export function emptyButtonMap(map: RemoteSlotMap, screenless = false): boolean {
  return Object.entries(map).every(([key, section]) => {
    if (key === 'remote' || key === 'deviceOrder' || (screenless && key === 'devices')) return true;
    if (
      !['activities', 'devices', 'layers'].includes(key) ||
      !section ||
      typeof section !== 'object'
    )
      return false;
    return Object.values(section).every(
      (bindings) =>
        !!bindings &&
        typeof bindings === 'object' &&
        Object.entries(bindings).every(
          ([name, value]) =>
            (screenless && key === 'activities' && screenOnly.has(name)) ||
            (key === 'activities' && (name === 'deviceOrder' || name === 'navKeys')) ||
            ((name === 'screen_buttons' || name === 'favorites') &&
              Array.isArray(value) &&
              !value.length),
        ),
    );
  });
}

export function keyMapOf(map: RemoteSlotMap, at: MapContext): Record<string, RemoteKeyBinding> {
  if (at.scope === 'device') {
    return (map.devices?.[at.deviceId] ?? {}) as Record<string, RemoteKeyBinding>;
  }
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

/** A remote's map with key layers: an RF slot's, or the Bluetooth remote's (docs/API.md 6.7). */
interface LayeredMap {
  layers?: Record<string, object>;
}

export function withLayer<M extends LayeredMap>(map: M, name: string): M {
  const layers = { ...(map.layers ?? {}) };
  layers[name] ??= {};
  return { ...map, layers };
}

export function withoutLayer<M extends LayeredMap>(map: M, name: string): M {
  const layers = { ...(map.layers ?? {}) };
  delete layers[name];
  return { ...map, layers };
}

/**
 * The map with the layer `from` named `to`, in its place among the layers: every key that toggles
 * it (a press, a long or double press, a screen button or a favourite) toggles it under its new
 * name.
 */
export function withRenamedLayer<M extends LayeredMap>(map: M, from: string, to: string): M {
  const follow = (value: unknown): unknown => {
    if (Array.isArray(value)) return value.map(follow);
    if (value === null || typeof value !== 'object') return value;
    const entry = Object.fromEntries(Object.entries(value).map(([key, v]) => [key, follow(v)]));
    const toggles = is(entry as RemoteBindingAction, 'layer_toggle') && entry['layer'] === from;
    return toggles ? { ...entry, layer: to } : entry;
  };
  const layers = Object.entries(map.layers ?? {}).map(([name, keys]) => [
    name === from ? to : name,
    keys,
  ]);
  return follow({ ...map, layers: Object.fromEntries(layers) }) as M;
}

/** A binding that does nothing, also instead of the fallback entry's (docs/API.md 7.6). */
export const NOTHING: RemoteKeyBinding = { type: 'none', action: 'none' };

/** Ends the activity: what Off's press does with none of its own. */
export const STOP_ACTIVITY: RemoteKeyBinding = { type: 'activity_stop', action: 'activity_stop' };

const is = (a: RemoteBindingAction, kind: string) => a.action === kind || a.type === kind;

/** The names the page shows activities and devices by. */
export interface Names {
  activities: readonly Activity[];
  devices: readonly Device[];
}

function describeAction(a: RemoteBindingAction | undefined, names: Names): string | null {
  if (!a || is(a, 'none')) return null;
  if (is(a, 'activity_start') || is(a, 'change_activity')) {
    const target = a.activityId ?? a.targetActivity ?? '';
    const found = names.activities.find((x) => String(x.id) === String(target));
    return `${t('remotes.action_activity_start')}: ${found?.name ?? target}`;
  }
  if (is(a, 'activity_stop') || is(a, 'poweroff')) return t('remotes.action_activity_stop');
  if (is(a, 'layer_toggle')) {
    return `${t('remotes.action_layer_toggle')}${a.layer ? ` (${a.layer})` : ''}`;
  }
  if (a.action === 'sleep_timer') return t('remotes.action_sleep_timer');
  if (is(a, 'help')) return t('remotes.action_help');
  if (a.command) {
    const device = deviceById(names.devices, a.deviceId ?? a.targetDevice ?? '');
    if (!device) return a.command;
    // The Hub ignores a step on any other command.
    const spec = bindingValueSpec(device, a, names.devices);
    const by = spec?.kind === 'slider' ? a.by : undefined;
    return `${device.name} › ${nameWithStep(a.command, spec, by)}`;
  }
  return a.action ?? a.type ?? null;
}

/**
 * "TV › Mute · Long press: Stop activity", or Unmapped. `tap` names what a press does when the
 * binding has no press of its own (Off ends the activity).
 */
export function summarizeBinding(
  binding: RemoteKeyBinding | null | undefined,
  names: Names,
  tap: string | null = null,
): string {
  if (!binding || typeof binding !== 'object') return tap ?? t('remotes.unmapped');
  const short = describeAction(binding, names) ?? tap;
  const long = describeAction(binding.longPress, names);
  const double = describeAction(binding.doublePress, names);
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

/** The older action names hub_rf still runs (rf_keymap.c), and the kind each one is. */
const ALIAS_KINDS: Readonly<Record<string, ActionKind>> = {
  change_activity: 'activity_start',
  poweroff: 'activity_stop',
};

export function actionKindOf(target: RemoteBindingAction | null): ActionKind {
  if (!target || is(target, 'none')) return 'none';
  if (target.action === 'sleep_timer') return 'sleep_timer';
  const alias = Object.keys(ALIAS_KINDS).find((name) => is(target, name));
  if (alias) return ALIAS_KINDS[alias]!;
  return NAMED_KINDS.find((kind) => is(target, kind)) ?? 'command';
}

/** The editor's fields for one stage. */
export interface ActionForm {
  action: ActionKind;
  deviceId: string;
  /**
   * The command's place among the device's, as a string (a select's value): a combined device
   * can have one name on several transports (docs/API.md 3.10). Empty for none.
   */
  commandIndex: string;
  /**
   * The fixed value of a Home Assistant slider or select (docs/API.md 12.4), as the value field
   * shows it: a percentage, an option or a step ("by -5"); empty for none and for any other
   * command.
   */
  value: string;
  activityId: string;
  /** A number field's value; empty opens the remote's Sleep Timer screen. */
  sleepMinutes: string | number;
  layer: string;
  layerOnDevice: string;
  layerOnCommand: string;
  layerOnValue: string;
  layerOffDevice: string;
  layerOffCommand: string;
  layerOffValue: string;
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
  const index = target?.command ? commandIndex(commandsOf(device), target) : firstOffered(device);
  const valueOf = (
    of: ({ deviceId?: string; command?: string } & FixedValue) | null | undefined,
  ) => {
    const device = deviceById(devices, of?.deviceId ?? '');
    return of ? boundText(bindingValueSpec(device, of, devices), of) : '';
  };
  return {
    action: actionKindOf(target),
    deviceId,
    commandIndex: index >= 0 ? String(index) : '',
    value: target?.command ? valueOf({ ...target, deviceId }) : '',
    activityId:
      target?.activityId ??
      target?.targetActivity ??
      String(startableActivities(activities)[0]?.id ?? ''),
    sleepMinutes: target?.minutes !== undefined ? String(target.minutes) : '',
    layer: target?.layer ?? '',
    layerOnDevice: target?.on?.deviceId ?? '',
    layerOnCommand: target?.on?.command ?? '',
    layerOnValue: valueOf(target?.on),
    layerOffDevice: target?.off?.deviceId ?? '',
    layerOffCommand: target?.off?.command ?? '',
    layerOffValue: valueOf(target?.off),
    confirm: Boolean(draft.confirm),
    longMs: draft.longPressMs ? String(draft.longPressMs) : '',
    doubleMs: draft.doublePressMs ? String(draft.doublePressMs) : '',
  };
}

/** The longest sleep timer a binding starts, in minutes (docs/API.md 4.4a). */
export const SLEEP_TIMER_MAX_MINUTES = 240;

/**
 * The `minutes` of a sleep timer binding from its number field, kept to 0 to 240; none for an
 * empty field, which opens the remote's Sleep Timer screen instead.
 */
export function withMinutes(value: string | number): { minutes?: number } {
  // An emptied number field binds `null`, which reads as no number here too.
  const text = String(value ?? '').trim();
  const minutes = text === '' ? NaN : Math.round(Number(text));
  if (Number.isNaN(minutes)) return {};
  return { minutes: Math.min(Math.max(minutes, 0), SLEEP_TIMER_MAX_MINUTES) };
}

/**
 * The fixed value or step (docs/API.md 12.4) of `prev` when it still names `deviceId` and `command`:
 * an edit keeps it, a binding to another command drops it (it was that command's value).
 */
export function keptValue(
  prev:
    | ({ deviceId?: string; targetDevice?: string; command?: string } & FixedValue)
    | null
    | undefined,
  deviceId: string,
  command: string,
): FixedValue {
  if (!prev || (prev.deviceId ?? prev.targetDevice) !== deviceId || prev.command !== command) {
    return {};
  }
  const { value, by } = prev;
  return { ...(value != null && { value }), ...(by != null && { by }) };
}

/**
 * The value a binding to `target` is saved with: the form's for a Home Assistant slider or select
 * (the stored one while the form still shows it, {@link boundValue}); for any other command the
 * stored one is kept as before, which the Hub ignores (docs/API.md 12.4). `prev` is the binding
 * before the edit, null when it named another slot of the same name.
 */
export function fixedValue(
  devices: readonly Device[],
  target: { deviceId: string; command: string; commandId?: string; transport?: string },
  prev:
    | ({ deviceId?: string; targetDevice?: string; command?: string } & FixedValue)
    | null
    | undefined,
  text: string,
): FixedValue {
  const kept = keptValue(prev, target.deviceId, target.command);
  const spec = bindingValueSpec(deviceById(devices, target.deviceId), target, devices);
  return spec ? boundValue(spec, kept, text) : kept;
}

/** The action the form describes. */
export function buildAction(
  form: ActionForm,
  {
    devices,
    existing,
    ignoreDefault = false,
    nothing = NOTHING,
  }: {
    devices: readonly Device[];
    /** The stage's action before the edit: a script binding is kept as it is. */
    existing: RemoteBindingAction | null;
    /** None stores `nothing`, so the key does not take the fallback entry's press. */
    ignoreDefault?: boolean;
    /** What None means when it overrides that press: {@link NOTHING}, or Off's end of the activity. */
    nothing?: RemoteBindingAction;
  },
): RemoteBindingAction | null {
  switch (form.action) {
    case 'none':
      return ignoreDefault ? { ...nothing } : null;
    case 'command': {
      const device = deviceById(devices, form.deviceId) ?? devices[0];
      const command = form.commandIndex ? commandsOf(device)[Number(form.commandIndex)] : null;
      if (!form.deviceId || !command) return null;
      // the same slot only: one name can be on two transports of a combined device
      const same =
        existing && commandIndex(commandsOf(device), existing) === Number(form.commandIndex);
      return {
        type: 'command',
        action: 'device_cmd',
        deviceId: form.deviceId,
        command: command.name,
        ...commandSlot(command),
        ...fixedValue(
          devices,
          { deviceId: form.deviceId, command: command.name, ...commandSlot(command) },
          same ? existing : null,
          form.value,
        ),
      };
    }
    case 'activity_start':
      if (!form.activityId) return null;
      return {
        type: 'activity_start',
        action: 'activity_start',
        activityId: form.activityId,
      };
    case 'activity_stop':
    case 'help':
      return { type: form.action, action: form.action };
    case 'sleep_timer':
      return {
        type: 'sleep_timer',
        action: 'sleep_timer',
        ...withMinutes(form.sleepMinutes),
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
                ...fixedValue(
                  devices,
                  { deviceId: form.layerOnDevice, command: form.layerOnCommand },
                  existing?.on,
                  form.layerOnValue,
                ),
              },
            }
          : {}),
        ...(form.layerOffDevice && form.layerOffCommand
          ? {
              off: {
                deviceId: form.layerOffDevice,
                command: form.layerOffCommand,
                ...fixedValue(
                  devices,
                  { deviceId: form.layerOffDevice, command: form.layerOffCommand },
                  existing?.off,
                  form.layerOffValue,
                ),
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

/** The form fields that are the key's own settings rather than its action. */
const KEY_SETTINGS: ReadonlySet<keyof ActionForm> = new Set(['confirm', 'longMs', 'doubleMs']);

const sameFields = (a: ActionForm, b: ActionForm, skip?: ReadonlySet<keyof ActionForm>) =>
  (Object.keys(a) as (keyof ActionForm)[]).every(
    (field) => skip?.has(field) || a[field] === b[field],
  );

/** Whether two forms describe the same action, whatever the key's own settings. */
export const sameAction = (a: ActionForm, b: ActionForm): boolean => sameFields(a, b, KEY_SETTINGS);

/** Whether two forms are the same, the key's own settings included. */
export const sameForm = (a: ActionForm, b: ActionForm): boolean => sameFields(a, b);

/**
 * A stage's stored action without the key's own settings (its other presses, timings and
 * confirmation), so that an untouched stage is saved as it was stored.
 */
export function storedAction(target: RemoteBindingAction): RemoteBindingAction {
  const action: RemoteKeyBinding = { ...target };
  for (const field of [...MULTI_PRESS, 'confirm'] as const) delete action[field];
  return action;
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
