import type { BtRemoteMap } from '../../../lib/services/types';
import type { BtKey } from './b25-keys';

/**
 * The Consumer usages `hub_btstack` has names for (`k_consumer_btns` in
 * payload/source/hub_btstack/bt_remote.c), in its order. It reports any other usage by a generic
 * name, `consumer_0x00ab` (docs/API.md 6.7).
 */
export const CONSUMER_NAMES: readonly (readonly [usage: number, name: string])[] = [
  [0x0042, 'up'],
  [0x0043, 'down'],
  [0x0044, 'left'],
  [0x0045, 'right'],
  [0x0041, 'select'],
  [0x0223, 'home'],
  [0x0224, 'back'],
  [0x0030, 'power'],
  [0x01bb, 'input'],
  [0x00e2, 'mute'],
  [0x00e9, 'vol_up'],
  [0x00ea, 'vol_down'],
  [0x0069, 'red'],
  [0x006a, 'green'],
  [0x006c, 'yellow'],
  [0x006b, 'blue'],
  [0x006d, 'blue'],
  [0x0061, 'guide'],
  [0x008d, 'live_tv'],
  [0x01bd, 'info'],
  [0x009c, 'ch_up'],
  [0x009d, 'ch_down'],
  [0x0077, 'youtube'],
  [0x0078, 'netflix'],
  [0x0079, 'prime_video'],
  [0x007a, 'google_play'],
  [0x0096, 'settings'],
  [0x0221, 'assistant'],
  [0x022a, 'watchlist'],
  [0x009f, 'settings'],
  [0x0187, 'tv'],
  [0x019c, 'profile'],
  [0x0040, 'settings'],
  [0x021f, 'search'],
  [0x00b4, 'rewind'],
  [0x00cd, 'play_pause'],
  [0x00b3, 'fast_forward'],
  [0x00b2, 'record'],
  [0x00b7, 'stop'],
];

const GENERIC = /^consumer_0x([0-9a-f]{4})$/;

export const isConsumerId = (id: string) => GENERIC.test(id);

const genericName = (usage: number) => `consumer_0x${usage.toString(16).padStart(4, '0')}`;

/** The generic names a named key's binding may be saved under, in the order the Hub tries them. */
export const genericNames = (key: string): string[] =>
  CONSUMER_NAMES.filter(([, name]) => name === key).map(([usage]) => genericName(usage));

/** The name the Hub reports a key by: a generic name whose usage has a name since is that key. */
export function reportedName(id: string): string {
  const usage = GENERIC.exec(id)?.[1];
  if (!usage) return id;
  return CONSUMER_NAMES.find(([each]) => each === parseInt(usage, 16))?.[1] ?? id;
}

/** A key the Hub has no name for, shown by its usage; null for any other name. */
export function consumerKey(id: string): BtKey | null {
  const usage = GENERIC.exec(id)?.[1];
  if (!usage || reportedName(id) !== id) return null;
  return { id, nameKey: 'b25.key_consumer', text: `0x${usage.toUpperCase()}` };
}

/** The keys without a name that the map binds, in any activity or layer. */
export function mappedConsumerKeys(map: BtRemoteMap): string[] {
  const contexts = [...Object.values(map.activities ?? {}), ...Object.values(map.layers ?? {})];
  return [...new Set(contexts.flatMap((keys) => Object.keys(keys ?? {})))].filter(consumerKey);
}
