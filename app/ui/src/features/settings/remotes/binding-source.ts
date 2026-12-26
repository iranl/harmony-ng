import type { Device, RemoteKeyBinding, RemoteSlotMap } from '../../../lib/services/types';
import { commandsOf, deviceById, type MapContext } from './button-map';

/**
 * Where a key's binding comes from, in the order the Hub looks (payload/source/rf_keymap.c,
 * docs/API.md 7.6): the scope's own binding, the fallback entry of the activities ("Off / idle"),
 * the device's command named like the key, or the Hub itself for Off. A home control key that a
 * device's page leaves alone does what it does in the activity. Pure functions.
 */
export type BindingSource = 'here' | 'default' | 'name' | 'fixed' | 'none';

export interface ResolvedBinding {
  source: BindingSource;
  /** What the key does; null when it does nothing. */
  binding: RemoteKeyBinding | null;
}

/** The switches of an activity's favourites grid, under both names the Hub reads (rf_button_list.c). */
export const FAVORITES_OPTIONS = {
  enabled: ['favoritesEnabled', 'favorites_enabled'],
  iconOnly: ['favoritesIconOnly', 'favorites_icon_only'],
} as const;

/** The page a touch remote opens an activity on: its commands, its number pad or its favourites. */
export type StartPage = 'commands' | 'numpad' | 'favorites';

/**
 * An activity's own fields, which the Hub sends for each entry: its lists, the grid's switches, the
 * page it opens on, its navigation keys and the order of its devices.
 */
const OWN_FIELDS = [
  'screen_buttons',
  'favorites',
  ...Object.values(FAVORITES_OPTIONS).flat(),
  'startPage',
  'numpadFirst',
  'navKeys',
  'deviceOrder',
];

/** The activities' "Off / idle" entry, which the editor's Off context shows. */
export const OFF_ID = '-1';

type Activities = RemoteSlotMap['activities'];
type Entry = Record<string, unknown>;

const isEntry = (value: unknown): value is Entry =>
  value !== null && typeof value === 'object' && !Array.isArray(value);

/** Whether a binding does something: not `none`, and an action, a command or a multi-press. */
export function isBound(binding: RemoteKeyBinding | null | undefined): boolean {
  if (!binding || binding.type === 'none' || binding.action === 'none') return false;
  return Boolean(
    binding.action ||
    binding.type ||
    binding.command ||
    binding.activityId ||
    binding.longPress ||
    binding.doublePress,
  );
}

/**
 * The key of the entry the Hub falls back to (fallback_activity_obj): `-1`, then `default`, then
 * the map's only non-empty activity; null when there is none.
 */
export function fallbackId(activities: Activities): string | null {
  if (OFF_ID in activities) return OFF_ID;
  if ('default' in activities) return 'default';
  const filled = Object.entries(activities).filter(
    ([, entry]) => isEntry(entry) && Object.keys(entry).length > 0,
  );
  return filled.length === 1 ? filled[0]![0] : null;
}

/** The fallback entry; a `-1` or `default` that is not an object ends the search with nothing. */
export function fallbackEntry(activities: Activities): Entry | null {
  const id = fallbackId(activities);
  const entry = id === null ? null : activities[id];
  return isEntry(entry) ? entry : null;
}

/** Whether the fallback entry is one for every activity (`-1`, `default`), not another activity. */
export const explicitFallback = (id: string | null): boolean => id === OFF_ID || id === 'default';

/**
 * The activities with their fallback written as `-1`: a copy of the only activity's keys (its
 * lists and favourites switches stay its own, or the Hub would send them twice), or an empty entry when there is no fallback. The Hub resolves
 * every key as before, and no later edit can make another activity the fallback.
 */
function withExplicitFallback(activities: Activities): Activities {
  const id = fallbackId(activities);
  if (explicitFallback(id)) return activities;
  const keys = id === null ? {} : { ...activities[id] };
  for (const field of OWN_FIELDS) delete keys[field];
  return { ...activities, [OFF_ID]: JSON.parse(JSON.stringify(keys)) as Entry };
}

/** The number pad's fields, which the Hub reads together from one entry (numpadDeviceOf()). */
const NUMPAD_FIELDS = ['numpadDevice', 'numpadDisabled'];

/** The fallback entry's number pad fields, for an activity that gets its first field of its own. */
function inheritedNumpad(activities: Activities): Entry {
  const fallback = fallbackEntry(activities) ?? {};
  return Object.fromEntries(
    NUMPAD_FIELDS.flatMap((field) => (field in fallback ? [[field, fallback[field]]] : [])),
  );
}

/**
 * Sets (or, with null, removes) a field of an activity's entry: a key's binding, or an option
 * such as `numpadDevice`. The Off context edits the fallback entry. When the edit would change
 * which entry is the fallback (an activity left empty, a second one filled, Off bound in a map
 * without `-1`), the fallback is first made explicit, so the keys of the other activities keep
 * resolving as they did. An activity that took its number pad from the fallback keeps it.
 */
export function withActivityKey(
  map: RemoteSlotMap,
  activityId: string,
  key: string,
  value: unknown,
): RemoteSlotMap {
  const edit = (activities: Activities): Activities => {
    const id = fallbackId(activities);
    const target = activityId === OFF_ID && explicitFallback(id) ? id! : activityId;
    const own = activities[target];
    const inherits = !NUMPAD_FIELDS.includes(key) && (!isEntry(own) || navOnly(own));
    let entry: Entry = { ...own };
    if (value === null) delete entry[key];
    else entry[key] = value;
    if (inherits && Object.keys(entry).length > 0 && !navOnly(entry))
      entry = { ...inheritedNumpad(activities), ...entry };
    const next = { ...activities, [target]: entry };
    if (Object.keys(entry).length === 0 && !explicitFallback(target)) delete next[target];
    return next;
  };
  const before = fallbackId(map.activities);
  let activities = edit(map.activities);
  if (fallbackId(activities) !== before) activities = edit(withExplicitFallback(map.activities));
  return { ...map, activities };
}

/**
 * The page an activity opens on (`startPage`, docs/API.md): `numpad` or `favorites`, else its
 * commands. A map saved before `startPage` has `numpadFirst: true` for the number pad, read the
 * same way as the Hub does (rf_config_push.c).
 */
export function startPageOf(map: RemoteSlotMap, activityId: string): StartPage {
  const entry = map.activities[activityId];
  if (!isEntry(entry)) return 'commands';
  const page = entry['startPage'];
  if (typeof page === 'string')
    return page === 'numpad' || page === 'favorites' ? page : 'commands';
  return entry['numpadFirst'] === true ? 'numpad' : 'commands';
}

/**
 * The map with the activity opening on `page`: `startPage` set, or removed for its commands, and
 * the older `numpadFirst` dropped.
 */
export function withStartPage(
  map: RemoteSlotMap,
  activityId: string,
  page: StartPage,
): RemoteSlotMap {
  const entry = map.activities[activityId];
  const cleared =
    isEntry(entry) && 'numpadFirst' in entry
      ? withActivityKey(map, activityId, 'numpadFirst', null)
      : map;
  return withActivityKey(cleared, activityId, 'startPage', page === 'commands' ? null : page);
}

/**
 * The map with the key bound to `draft` in the page's context, or unbound when the draft binds
 * nothing. A layer keeps an empty entry: it still exists, and binds nothing.
 */
export function withBinding(
  map: RemoteSlotMap,
  at: MapContext,
  key: string,
  draft: RemoteKeyBinding,
): RemoteSlotMap {
  const acts = Boolean(
    draft.action || draft.type || draft.command || draft.longPress || draft.doublePress,
  );
  const binding = acts ? draft : null;
  if (at.scope === 'activity') return withActivityKey(map, at.activityId, key, binding);
  const section = at.scope === 'device' ? 'devices' : 'layers';
  const owner = at.scope === 'device' ? at.deviceId : at.layer;
  const entries: Record<string, Record<string, unknown>> = { ...map[section] };
  const entry = { ...entries[owner] };
  if (binding) entry[key] = binding;
  else delete entry[key];
  entries[owner] = entry;
  if (section === 'devices' && Object.keys(entry).length === 0) delete entries[owner];
  return { ...map, [section]: entries };
}

const NUMBER_KEY = /^Number(\d|Plus|Enter)$/;

/**
 * The names stock device configurations give a key, tried in this order when the device has no
 * command of the key's own name (k_button_aliases in rf_keymap.c).
 */
const BUTTON_ALIASES: Readonly<Record<string, readonly string[]>> = {
  VolumeMute: ['Mute'],
  Back: ['Return'],
  ...Object.fromEntries([...'0123456789'].map((digit) => [`Number${digit}`, [digit]])),
  NumberPlus: ['-', '.', 'Dash'],
  NumberEnter: ['Enter', 'Ent', '#'],
};

/** The device's command the Hub sends for a key nothing binds: same name, or an alias. */
export function sameNameCommand(device: Device | null, key: string): string | null {
  const commands = commandsOf(device);
  for (const name of [key, ...(BUTTON_ALIASES[key] ?? [])]) {
    const found = commands.find((command) => command.name.toLowerCase() === name.toLowerCase());
    if (found) return found.name;
  }
  return null;
}

/** A device's page binding of the key, or its command named like the key. */
function fromDevice(map: RemoteSlotMap, devices: readonly Device[], deviceId: string, key: string) {
  const own = map.devices?.[deviceId]?.[key];
  if (isEntry(own)) return { source: 'here' as const, binding: own };
  const command = sameNameCommand(deviceById(devices, deviceId), key);
  return command
    ? { source: 'name' as const, binding: { action: 'device_cmd', deviceId, command } }
    : { source: 'none' as const, binding: null };
}

/**
 * The home control keys: the lights, the plugs and the rocker (home_key_index in rf_keymap.c). A
 * device's page sends their entry as it is stored, the press too: any device's command.
 */
export const HOME_KEYS: ReadonlySet<string> = new Set([
  'Ha1',
  'Ha2',
  'Ha3',
  'Ha4',
  'RockerUp',
  'RockerDown',
]);

/**
 * A key on a device's page. A home control key that the page has no entry for, and the device no
 * command of its name, does what it does in the activity (home_key_leaves_page in rf_keymap.c);
 * nothing when that asks for a confirm, which the remote does not show there.
 */
function onDevicePage(
  map: RemoteSlotMap,
  devices: readonly Device[],
  at: MapContext,
  key: string,
): ResolvedBinding {
  const found = fromDevice(map, devices, at.deviceId, key);
  const page = map.devices?.[at.deviceId];
  if (found.binding || !HOME_KEYS.has(key) || (page && Object.hasOwn(page, key))) return found;
  const { binding } = resolveBinding(map, { ...at, scope: 'activity' }, key, devices);
  return binding && binding.confirm !== true ? { source: 'default', binding } : found;
}

/** An entry holding only its navigation keys or the order of its devices binds nothing of its own
 * (rf_map_entry_nav_only()). */
function navOnly(entry: Entry): boolean {
  const keys = Object.keys(entry);
  return keys.length > 0 && keys.every((k) => k === 'navKeys' || k === 'deviceOrder');
}

/** The activity's number pad device, as hub_rf finds it: its own entry, or the fallback's when it has
 * none or one that binds nothing. */
function numpadDeviceOf(activities: Activities, activityId: string): string | null {
  const own = activities[activityId];
  const entry = isEntry(own) && !navOnly(own) ? own : fallbackEntry(activities);
  if (!entry || entry['numpadDisabled']) return null;
  const device = entry['numpadDevice'];
  return typeof device === 'string' && device ? device : null;
}

export const OFF_KEY = 'PowerOffActivity';

/** Whether a binding has a press of its own (binding_has_explicit_short in rf_keymap.c). */
export function hasOwnPress(binding: RemoteKeyBinding | null | undefined): boolean {
  if (!binding) return false;
  const action = binding.action ?? binding.type;
  return (
    (typeof action === 'string' && action !== '') ||
    typeof binding.command === 'string' ||
    typeof binding.commandId === 'string'
  );
}

/** Off's binding with a long or double press and no press: Off's press still ends the activity. */
export function holdsOnly(binding: RemoteKeyBinding | null): boolean {
  const holds = binding !== null && (isEntry(binding.longPress) || isEntry(binding.doublePress));
  return holds && !hasOwnPress(binding);
}

/**
 * Off on a remote that sends it (rf_keymap.c): found as any key, in the activity's entry then
 * the fallback entry. Nothing found, or only a long or double press, and its press ends the
 * activity (fixed); a binding with a press of its own runs that press, and one with no press at
 * all (`{}`, `null`) makes Off do nothing.
 */
function resolveOff(map: RemoteSlotMap, at: MapContext): ResolvedBinding {
  const activities = map.activities;
  const own = at.activityId === OFF_ID ? undefined : activities[at.activityId];
  const fallback = fallbackEntry(activities);
  let found: [BindingSource, unknown] | null = null;
  if (isEntry(own) && Object.hasOwn(own, OFF_KEY)) found = ['here', own[OFF_KEY]];
  else if (fallback && Object.hasOwn(fallback, OFF_KEY)) {
    const ownFallback = at.activityId === OFF_ID && explicitFallback(fallbackId(activities));
    found = [ownFallback ? 'here' : 'default', fallback[OFF_KEY]];
  }
  if (!found) return { source: 'fixed', binding: null };
  const [source, value] = found;
  const binding = isEntry(value) ? value : null;
  return { source: holdsOnly(binding) ? 'fixed' : source, binding };
}

/**
 * What a key does in the page's context, and where that comes from. A touch remote ends the
 * activity on Off itself and never sends the key: fixed, with no binding. A remote that sends
 * Off as a key (`offIsKey`: Companion, Smart Control, Smart Keyboard) looks it up in the map
 * ({@link resolveOff}).
 */
export function resolveBinding(
  map: RemoteSlotMap,
  at: MapContext,
  key: string,
  devices: readonly Device[],
  { offIsKey = false }: { offIsKey?: boolean } = {},
): ResolvedBinding {
  if (key === OFF_KEY && !offIsKey) return { source: 'fixed', binding: null };
  if (at.scope === 'layer') {
    // A key the layer names, null included, is the layer's: hub_rf then reads no activity.
    const layer = at.layer ? map.layers?.[at.layer] : undefined;
    if (!layer || !Object.hasOwn(layer, key)) return { source: 'none', binding: null };
    const own = layer[key];
    return { source: 'here', binding: isEntry(own) ? own : null };
  }
  if (key === OFF_KEY) {
    return at.scope === 'activity' ? resolveOff(map, at) : { source: 'fixed', binding: null };
  }
  if (at.scope === 'device') return onDevicePage(map, devices, at, key);
  const own = ownBinding(map, at, key);
  if (own) return own;
  const numpadDevice = NUMBER_KEY.test(key) ? numpadDeviceOf(map.activities, at.activityId) : null;
  // A known number pad device ends the search: hub_rf then skips the fallback entry.
  if (numpadDevice && deviceById(devices, numpadDevice)) {
    const found = fromDevice(map, devices, numpadDevice, key);
    return found.binding ? { ...found, source: 'name' } : found;
  }
  return fallbackBinding(map, at, key);
}

/** A key's binding in the activity's own entry; null when the entry does not name the key. */
function ownBinding(map: RemoteSlotMap, at: MapContext, key: string): ResolvedBinding | null {
  const entry = at.activityId === OFF_ID ? undefined : map.activities[at.activityId];
  if (!isEntry(entry) || !Object.hasOwn(entry, key)) return null;
  const own = entry[key];
  // A binding that is not an object (null in a hand-edited map) ends the search.
  return isEntry(own) ? { source: 'here', binding: own } : { source: 'none', binding: null };
}

/** A key's binding in the fallback entry: the Off context's own, an activity's default. */
function fallbackBinding(map: RemoteSlotMap, at: MapContext, key: string): ResolvedBinding {
  const activities = map.activities;
  const binding = fallbackEntry(activities)?.[key];
  if (!isEntry(binding)) return { source: 'none', binding: null };
  const ownFallback = at.activityId === OFF_ID && explicitFallback(fallbackId(activities));
  return { source: ownFallback ? 'here' : 'default', binding };
}

/**
 * What the activity's key, or a home control key on a device's page, would do with no binding of
 * its own there; null where nothing is inherited.
 */
export function inheritedBinding(
  map: RemoteSlotMap,
  at: MapContext,
  key: string,
  devices: readonly Device[],
  options: { offIsKey?: boolean } = {},
): ResolvedBinding | null {
  if (at.scope === 'device' && HOME_KEYS.has(key)) {
    const page = { ...map.devices?.[at.deviceId] };
    delete page[key];
    const devicePages = { ...map.devices, [at.deviceId]: page };
    return resolveBinding({ ...map, devices: devicePages }, at, key, devices, options);
  }
  if (at.scope !== 'activity' || at.activityId === OFF_ID) return null;
  const entry = { ...map.activities[at.activityId] };
  delete entry[key];
  const without = { ...map, activities: { ...map.activities, [at.activityId]: entry } };
  return resolveBinding(without, at, key, devices, options);
}

/** What None on a key's press stores: "nothing", Off's end of the activity, or no press. */
export type NoneAction = 'nothing' | 'stop' | null;

/**
 * What None on the key's press stores, from what the key does now (`current`) and without the
 * context's binding (`inherited`). A key that would inherit a press gets "nothing" over it. So does
 * a home control key on a device's page (`onPage`) in any case: what it inherits there depends on
 * the activity that runs.
 *
 * Off on a remote that sends it (`offIsKey`), where a long or double press alone makes its press
 * end the activity. In a key layer (`inLayer`), None stores "nothing", so that a hold set with it
 * cannot make the press end the activity (Remove the binding gives the layer's Off back to the
 * activity); the exception is a layer Off with only a hold, whose press ends the activity: None
 * there stores the stop, which keeps ending it once the hold is removed. In an activity, an Off
 * that does nothing keeps doing nothing, and None otherwise ends the activity: no press when Off
 * would without its binding, else a stop.
 */
export function noneAction(
  key: string,
  current: ResolvedBinding,
  inherited: ResolvedBinding | null,
  { offIsKey, inLayer, onPage = false }: { offIsKey: boolean; inLayer: boolean; onPage?: boolean },
): NoneAction {
  if (key === OFF_KEY && offIsKey) {
    if (inLayer) return holdsOnly(current.binding) ? 'stop' : 'nothing';
    const named = current.source === 'here' || current.source === 'default';
    if (named && !isBound(current.binding)) return 'nothing';
    return inherited && inherited.source !== 'fixed' ? 'stop' : null;
  }
  if (onPage && HOME_KEYS.has(key)) return 'nothing';
  return inherited && hasOwnPress(inherited.binding) ? 'nothing' : null;
}
