import type { Activity, RemoteSlotMap } from '../../../lib/services/types';
import { OFF_ID, withActivityKey } from './binding-source';
import { startableActivities } from './button-map';
import { TOUCH_REMOTE } from './remote-drawings';

/**
 * The physical navigation keys of a touch remote (docs/API.md 7.6, `navKeys`): per activity, and
 * for Off (no activity running), the key that does each screen action. A key with an action drives
 * the screen in that activity and is not sent to the Hub. Without the touchscreen every activity
 * needs all six, and a remote fills a missing one with its old key (docs/REMOTE.md).
 */
export const NAV_ROLES = ['up', 'down', 'left', 'right', 'select', 'back'] as const;
export type NavRole = (typeof NAV_ROLES)[number];
export type NavKeys = Partial<Record<NavRole, string>>;

/** The keys of the old Physical Button Nav switch: the rocker and the four home control keys. */
export const DEFAULT_NAV_KEYS: Readonly<Record<NavRole, string>> = {
  up: 'RockerUp',
  down: 'RockerDown',
  left: 'Ha2',
  right: 'Ha4',
  select: 'Ha1',
  back: 'Ha3',
};

/**
 * The keys that can navigate: the touch remote's hard keys. Not Off, which the remote handles
 * itself, nor the Activities and Devices buttons under the screen (not in the picture's keys).
 */
export const NAV_KEY_CHOICES: readonly string[] = TOUCH_REMOTE.keys
  .map((key) => key.id)
  .filter((id) => id !== 'PowerOffActivity');

/** Off's entry as the Hub reads it: `-1`, else `default`. */
function entryOf(map: RemoteSlotMap, activityId: string): Record<string, unknown> | undefined {
  const entry =
    activityId === OFF_ID
      ? (map.activities[OFF_ID] ?? map.activities['default'])
      : map.activities[activityId];
  return entry && typeof entry === 'object' ? (entry as Record<string, unknown>) : undefined;
}

/** The navigation keys of an activity (or Off): only roles with a key name. */
export function navKeysOf(map: RemoteSlotMap, activityId: string): NavKeys {
  const raw = entryOf(map, activityId)?.['navKeys'];
  if (!raw || typeof raw !== 'object' || Array.isArray(raw)) return {};
  const keys: NavKeys = {};
  for (const role of NAV_ROLES) {
    const key = (raw as Record<string, unknown>)[role];
    if (typeof key === 'string' && key) keys[role] = key;
  }
  return keys;
}

/** The role a key has in an activity (or Off), if any. */
export function navRoleOf(map: RemoteSlotMap, activityId: string, key: string): NavRole | null {
  const keys = navKeysOf(map, activityId);
  return NAV_ROLES.find((role) => keys[role] === key) ?? null;
}

function withNavKeys(map: RemoteSlotMap, activityId: string, keys: NavKeys): RemoteSlotMap {
  const value = Object.keys(keys).length > 0 ? keys : null;
  return withActivityKey(map, activityId, 'navKeys', value);
}

/**
 * The map with a role set to a key (or none, with null). A key does one role: the role that had
 * it loses it.
 */
export function withNavKey(
  map: RemoteSlotMap,
  activityId: string,
  role: NavRole,
  key: string | null,
): RemoteSlotMap {
  const keys: NavKeys = {};
  for (const other of NAV_ROLES) {
    const had = navKeysOf(map, activityId)[other];
    if (other !== role && had && had !== key) keys[other] = had;
  }
  if (key) keys[role] = key;
  return withNavKeys(map, activityId, keys);
}

/** The roles of an activity (or Off) without a key. */
export function missingNavRoles(map: RemoteSlotMap, activityId: string): NavRole[] {
  const keys = navKeysOf(map, activityId);
  return NAV_ROLES.filter((role) => !keys[role]);
}

/** The map with each role left without a key given its default key, when no other role has it. */
export function withDefaultNavKeys(map: RemoteSlotMap, activityId: string): RemoteSlotMap {
  const keys = { ...navKeysOf(map, activityId) };
  const used = new Set(Object.values(keys));
  for (const role of NAV_ROLES) {
    if (keys[role] || used.has(DEFAULT_NAV_KEYS[role])) continue;
    keys[role] = DEFAULT_NAV_KEYS[role];
    used.add(keys[role]);
  }
  return withNavKeys(map, activityId, keys);
}

/** The contexts a remote can be in: Off, then each activity it can start. */
export const navContexts = (activities: readonly Activity[]): string[] => [
  OFF_ID,
  ...startableActivities(activities).map((activity) => String(activity.id)),
];

/** The contexts that lack a navigation key: what a remote without its touchscreen needs set. */
export function incompleteNavContexts(
  map: RemoteSlotMap,
  activities: readonly Activity[],
): string[] {
  return navContexts(activities).filter((id) => missingNavRoles(map, id).length > 0);
}
