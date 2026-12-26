import type { Device, RemoteSlotMap } from '../../lib/services/types';
import { withKeyCommand } from '../activities/editor/control-roles';
import { navRoleOf } from '../settings/remotes/nav-keys';
import { remoteModel } from '../settings/remotes/remote-drawings';
import type { KeyBinding, KeyRole } from './keys';
import { sameCommand } from './layout';
import { MAPPED_KEYS, mappedKey, type ActivityKeys, type PairedRemote } from './mapped-keys';
import { cellAt, placeOf, withCell, withCommand, withFields } from './web-edit';
import { currentCell, webRemote, type WebLayout } from './web-layout';

/**
 * Copying keys between the web remote and a physical one, in one activity
 * (docs/BUTTON_EDITING_DESIGN.md 4.5): the keys of `MAPPED_KEYS`, by name, when the source's sends
 * a device command. What it sends counts, also when that is not set on the key itself: a web key
 * may follow a remote's map, a remote's key the map's Off entry. Pure functions.
 */

/**
 * Why a key is left alone: the source's sends no device command, the target's does something else,
 * or the web remote does not show it.
 */
export type SkipReason = 'source' | 'kept' | 'absent';

/** What a copy does to its target, a web layout or a button map. */
export interface KeyCopy<T = unknown> {
  readonly result: T;
  readonly changed: readonly KeyRole[];
  /** The keys that already send the same: nothing is written for them. */
  readonly same: readonly KeyRole[];
  readonly skipped: Readonly<Record<SkipReason, readonly KeyRole[]>>;
}

function copyKeys<T extends object>(
  target: T,
  source: (role: KeyRole) => KeyBinding | null | undefined,
  put: (target: T, role: KeyRole, binding: KeyBinding) => T | 'same' | SkipReason,
): KeyCopy<T> {
  let result = target;
  const keys: Record<'changed' | 'same' | SkipReason, KeyRole[]> = {
    changed: [],
    same: [],
    source: [],
    kept: [],
    absent: [],
  };
  for (const role of Object.keys(MAPPED_KEYS) as KeyRole[]) {
    const binding = source(role);
    const next = binding ? put(result, role, binding) : 'source';
    if (typeof next === 'string') keys[next].push(role);
    else {
      result = next;
      keys.changed.push(role);
    }
  }
  const { changed, same, ...skipped } = keys;
  return { result, changed, same, skipped };
}

const sendsSame = (a: KeyBinding | null | undefined, b: KeyBinding): boolean =>
  !!a && sameCommand(a, b) && a.value === b.value;

/** Whether the key drives the remote's own screen in the activity: it is then never sent. */
const navigates = ({ slot, map }: PairedRemote, activityId: string, key: string): boolean =>
  remoteModel(slot) === 'touch' && navRoleOf(map, activityId, key) !== null;

/**
 * The web remote's layout with the commands of a physical remote's keys. A key keeps its place, its
 * name, its colour and its hold, as when another command is picked for it.
 */
export function copyToWeb(
  layout: WebLayout,
  keys: Pick<ActivityKeys, 'bindings' | 'devices'>,
  remote: PairedRemote,
  activityId: string,
): KeyCopy<WebLayout> {
  const { devices } = keys;
  const { placed } = webRemote(layout, keys);
  return copyKeys(
    layout,
    (role) => {
      const key = MAPPED_KEYS[role]!;
      if (navigates(remote, activityId, key)) return null;
      return mappedKey(remote.map, activityId, key, devices);
    },
    (next, role, binding) => {
      const place = placeOf(next, role);
      if (!place) return 'absent';
      if (sendsSame(placed(role)?.binding, binding)) return 'same';
      const cell = withCommand(currentCell(cellAt(next, place)!, devices), binding);
      return withCell(next, place, withFields(cell, { value: binding.value }));
    },
  );
}

/**
 * The physical remote's map with the commands of the web remote's keys, wherever they are on it. A
 * key keeps its long and double press; one bound to something else than a device command, or that
 * drives the remote's screen, stays as it is.
 */
export function copyToRemote(
  remote: PairedRemote,
  activityId: string,
  layout: WebLayout,
  keys: Pick<ActivityKeys, 'bindings' | 'devices'>,
): KeyCopy<RemoteSlotMap> {
  const devices: readonly Device[] = keys.devices;
  const { placed } = webRemote(layout, keys);
  return copyKeys(
    remote.map,
    (role) => placed(role)?.binding,
    (map, role, binding) => {
      const key = MAPPED_KEYS[role]!;
      if (navigates(remote, activityId, key)) return 'kept';
      if (sendsSame(mappedKey(map, activityId, key, devices), binding)) return 'same';
      return withKeyCommand(map, activityId, key, binding, devices) ?? 'kept';
    },
  );
}
