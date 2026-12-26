import { getButtonMap } from '../../lib/services/button-maps';
import type { HubHttpClient } from '../../lib/services/http';
import { getRfStatus } from '../../lib/services/rf';
import { isRemote, rfSlots } from '../../lib/services/rf-status';
import type { Activity, Device, RemoteSlotMap, RfSlot } from '../../lib/services/types';
import { activityAt, roleDevices, sendsCommand } from '../activities/editor/control-roles';
import { resolveBinding } from '../settings/remotes/binding-source';
import { activityDevices, bindKeys, type KeyBindings, type KeyRole } from './keys';
import { legacyKeypadCell, savedKey } from './layout';
import type { LayoutSource } from './web-layout';

/**
 * The keypad's keys that follow the paired Harmony remotes (docs/UI_DESIGN.md 7.3): the editor's
 * Buttons step (7.4) writes the device of each control role into their button maps, and each of
 * these keys sends what the remote's key of the same name sends in the running activity.
 */

/** The remote's key (control-roles `ROLE_KEYS`) of each keypad key that has one. */
export const MAPPED_KEYS: Readonly<Partial<Record<KeyRole, string>>> = {
  volumeUp: 'VolumeUp',
  volumeDown: 'VolumeDown',
  mute: 'VolumeMute',
  up: 'DirectionUp',
  down: 'DirectionDown',
  left: 'DirectionLeft',
  right: 'DirectionRight',
  select: 'Select',
  back: 'Back',
  exit: 'Exit',
  menu: 'Menu',
  info: 'Info',
  guide: 'Guide',
  play: 'Play',
  pause: 'Pause',
  stop: 'Stop',
  rewind: 'Rewind',
  fastForward: 'FastForward',
  record: 'Record',
  channelUp: 'ChannelUp',
  channelDown: 'ChannelDown',
};

export interface MappedKeys {
  /** The keys a remote's map gives a device command; the others are left out. */
  keys: KeyBindings;
  /** The device of the number keys, by id; null when no map gives one. */
  numberDevice: string | null;
}

type MapHttp = Pick<HubHttpClient, 'get' | 'post'>;

/** A paired remote with its button map. */
export interface PairedRemote {
  readonly slot: RfSlot;
  readonly map: RemoteSlotMap;
}

/** The read of each paired remote's button map, in slot order. */
const mapReads = async (http: MapHttp): Promise<Promise<PairedRemote>[]> =>
  rfSlots(await getRfStatus(http))
    .filter(isRemote)
    .map(async (slot) => ({ slot, map: await getButtonMap(http, slot.slot) }));

/** The paired remotes with their button maps, in slot order; rejects when one cannot be read. */
export const readEveryRemote = async (http: MapHttp): Promise<PairedRemote[]> =>
  Promise.all(await mapReads(http));

/**
 * The paired remotes with their button maps, in slot order. One whose map cannot be read is left
 * out, and none is read when the RF status cannot be: the keypad then keeps its guess.
 */
export async function readRemotes(http: MapHttp): Promise<PairedRemote[]> {
  try {
    const reads = await Promise.allSettled(await mapReads(http));
    return reads.flatMap((read) => (read.status === 'fulfilled' ? [read.value] : []));
  } catch {
    return [];
  }
}

/** The key's device command in the map, found as the Hub finds it; null for anything else. */
export function mappedKey(
  map: RemoteSlotMap,
  activityId: string,
  key: string,
  devices: readonly Device[],
) {
  const { binding } = resolveBinding(map, activityAt(activityId), key, devices);
  const deviceId = binding?.deviceId ?? binding?.targetDevice;
  if (!binding || !sendsCommand(binding) || deviceId === undefined) return null;
  const { command, commandId, transport, plugin, value } = binding;
  if (typeof command !== 'string') return null;
  const button = { deviceId, command, commandId, transport, plugin, value };
  return savedKey(button, devices)?.binding ?? null;
}

/**
 * What the remotes' maps give the keypad while the activity runs: each key from the first remote,
 * in slot order, whose map sends a device command with it; a key bound to anything else, to a
 * device or a command that is gone, or to nothing, is left out. The number pad's device is the
 * first remote's that gives one to the number keys. `devices` is every device of the Hub, as the
 * Hub resolves a key with them.
 */
export function mappedKeys(
  maps: readonly RemoteSlotMap[],
  activityId: string,
  devices: readonly Device[],
): MappedKeys {
  const keys: KeyBindings = {};
  for (const [role, key] of Object.entries(MAPPED_KEYS) as [KeyRole, string][]) {
    for (const map of maps) {
      const binding = mappedKey(map, activityId, key, devices);
      if (binding) {
        keys[role] = binding;
        break;
      }
    }
  }
  const numberDevice =
    maps.map((map) => roleDevices(map, activityId, 'numbers', devices)[0]).find(Boolean) ?? null;
  return { keys, numberDevice };
}

export interface ActivityKeys extends LayoutSource {
  /** The activity's own devices; `devices` is every device of the Hub. */
  readonly own: readonly Device[];
  readonly mapped: MappedKeys;
}

/** What an activity's remote is made from: its devices' keys, those of the remotes' maps first. */
export function activityKeys(
  activity: Activity,
  devices: readonly Device[],
  maps: readonly RemoteSlotMap[],
): ActivityKeys {
  const own = activityDevices(activity, devices);
  const mapped = mappedKeys(maps, activity.id, devices);
  return {
    own,
    mapped,
    devices,
    bindings: { ...bindKeys(own), ...mapped.keys },
    keypadCell: legacyKeypadCell(own, devices),
  };
}
