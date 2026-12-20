import back from '@phosphor-icons/core/assets/regular/arrow-u-up-left.svg?raw';
import watchlist from '@phosphor-icons/core/assets/regular/bookmark-simple.svg?raw';
import down from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
import left from '@phosphor-icons/core/assets/regular/caret-left.svg?raw';
import right from '@phosphor-icons/core/assets/regular/caret-right.svg?raw';
import up from '@phosphor-icons/core/assets/regular/caret-up.svg?raw';
import settings from '@phosphor-icons/core/assets/regular/gear-six.svg?raw';
import home from '@phosphor-icons/core/assets/regular/house.svg?raw';
import info from '@phosphor-icons/core/assets/regular/info.svg?raw';
import guide from '@phosphor-icons/core/assets/regular/list.svg?raw';
import assistant from '@phosphor-icons/core/assets/regular/microphone.svg?raw';
import minus from '@phosphor-icons/core/assets/regular/minus.svg?raw';
import plus from '@phosphor-icons/core/assets/regular/plus.svg?raw';
import power from '@phosphor-icons/core/assets/regular/power.svg?raw';
import input from '@phosphor-icons/core/assets/regular/sign-in.svg?raw';
import mute from '@phosphor-icons/core/assets/regular/speaker-simple-x.svg?raw';
import liveTv from '@phosphor-icons/core/assets/regular/television-simple.svg?raw';
import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import { phosphorPaths } from '../../../lib/icons/phosphor';
import type { KeyState } from './b25-map';

export type B25KeyShape = 'round' | 'rect' | 'colour' | 'ok' | 'app';

/**
 * A key of a Bluetooth remote: `id` is the name `hub_btstack` gives it (`parse_button()` in
 * payload/source/hub_btstack/bt_remote.c) and the key of the map file.
 */
export interface BtKey {
  readonly id: string;
  /** Its name for a screen reader and the mapping sheet; digits and app names need none. */
  readonly nameKey?: MessageKey;
  /** What is printed on it, when it is not a symbol: a digit or an app's name. */
  readonly text?: string;
}

/**
 * One key of the Homatics B25. The box places it on the picture, in percent of its width and
 * height: the legacy UI's hotspots, on a picture cut below the last key (84% of the legacy one's
 * height) so that each key is 48 px at its full width.
 */
export interface B25Key extends BtKey {
  readonly icon?: readonly string[];
  readonly shape: B25KeyShape;
  readonly colour?: 'red' | 'green' | 'yellow' | 'blue';
  readonly box: readonly [left: number, top: number, width: number, height: number];
}

const icon = (svg: string) => phosphorPaths(svg);
const row = (top: number, keys: [string, MessageKey | undefined, number][]) =>
  keys.map(([id, nameKey, left]): B25Key => ({
    id,
    ...(nameKey ? { nameKey } : { text: id }),
    shape: 'round',
    box: [left, top, 14.7, 3.7],
  }));

/** The 38 keys, top to bottom, as the remote has them. */
export const B25_KEYS: readonly B25Key[] = [
  {
    id: 'power',
    nameKey: 'b25.key_power',
    icon: icon(power),
    shape: 'round',
    box: [13.1, 3.9, 14.7, 3.7],
  },
  {
    id: 'input',
    nameKey: 'b25.key_input',
    icon: icon(input),
    shape: 'round',
    box: [72.8, 3.9, 14.7, 3.7],
  },
  ...row(10.6, [
    ['1', undefined, 13.1],
    ['2', undefined, 42.4],
    ['3', undefined, 72.8],
  ]),
  ...row(16.1, [
    ['4', undefined, 13.1],
    ['5', undefined, 42.4],
    ['6', undefined, 72.8],
  ]),
  ...row(21.2, [
    ['7', undefined, 13.1],
    ['8', undefined, 42.4],
    ['9', undefined, 72.8],
  ]),
  {
    id: 'guide',
    nameKey: 'b25.key_guide',
    icon: icon(guide),
    shape: 'round',
    box: [13.1, 26.7, 14.7, 3.7],
  },
  ...row(26.7, [['0', undefined, 42.4]]),
  {
    id: 'info',
    nameKey: 'b25.key_info',
    icon: icon(info),
    shape: 'round',
    box: [72.8, 26.7, 14.7, 3.7],
  },
  {
    id: 'red',
    nameKey: 'b25.key_red',
    shape: 'colour',
    colour: 'red',
    box: [12.6, 31.9, 13.6, 3.2],
  },
  {
    id: 'green',
    nameKey: 'b25.key_green',
    shape: 'colour',
    colour: 'green',
    box: [33, 31.9, 13.6, 3.2],
  },
  {
    id: 'yellow',
    nameKey: 'b25.key_yellow',
    shape: 'colour',
    colour: 'yellow',
    box: [53.4, 31.9, 13.6, 3.2],
  },
  {
    id: 'blue',
    nameKey: 'b25.key_blue',
    shape: 'colour',
    colour: 'blue',
    box: [73.8, 31.9, 13.6, 3.2],
  },
  {
    id: 'watchlist',
    nameKey: 'b25.key_watchlist',
    icon: icon(watchlist),
    shape: 'round',
    box: [15.2, 40.5, 15.7, 3.9],
  },
  {
    id: 'assistant',
    nameKey: 'b25.key_assistant',
    icon: icon(assistant),
    shape: 'round',
    box: [39.8, 38.1, 20.9, 5.4],
  },
  {
    id: 'settings',
    nameKey: 'b25.key_settings',
    icon: icon(settings),
    shape: 'round',
    box: [69.1, 40.5, 15.7, 3.9],
  },
  { id: 'up', nameKey: 'b25.key_up', icon: icon(up), shape: 'round', box: [31.4, 44.5, 37.7, 5.6] },
  {
    id: 'left',
    nameKey: 'b25.key_left',
    icon: icon(left),
    shape: 'round',
    box: [12, 49.3, 22, 9.5],
  },
  { id: 'select', nameKey: 'b25.key_ok', shape: 'ok', box: [34.6, 50.1, 31.4, 8] },
  {
    id: 'right',
    nameKey: 'b25.key_right',
    icon: icon(right),
    shape: 'round',
    box: [66.5, 49.3, 22, 9.5],
  },
  {
    id: 'down',
    nameKey: 'b25.key_down',
    icon: icon(down),
    shape: 'round',
    box: [31.4, 58.1, 37.7, 5.6],
  },
  {
    id: 'back',
    nameKey: 'b25.key_back',
    icon: icon(back),
    shape: 'round',
    box: [14.7, 64.3, 15.7, 3.9],
  },
  {
    id: 'home',
    nameKey: 'b25.key_home',
    icon: icon(home),
    shape: 'round',
    box: [39.8, 65.5, 20.9, 5.4],
  },
  {
    id: 'live_tv',
    nameKey: 'b25.key_live_tv',
    icon: icon(liveTv),
    shape: 'round',
    box: [69.1, 64.3, 15.7, 3.9],
  },
  {
    id: 'vol_up',
    nameKey: 'b25.key_vol_up',
    icon: icon(plus),
    shape: 'rect',
    box: [14.7, 72.6, 16.8, 5.4],
  },
  {
    id: 'mute',
    nameKey: 'b25.key_mute',
    icon: icon(mute),
    shape: 'round',
    box: [41.9, 77, 15.7, 3.9],
  },
  {
    id: 'ch_up',
    nameKey: 'b25.key_ch_up',
    icon: icon(up),
    shape: 'rect',
    box: [68.6, 72.6, 16.8, 5.4],
  },
  {
    id: 'vol_down',
    nameKey: 'b25.key_vol_down',
    icon: icon(minus),
    shape: 'rect',
    box: [14.7, 80.1, 16.8, 5.4],
  },
  {
    id: 'ch_down',
    nameKey: 'b25.key_ch_down',
    icon: icon(down),
    shape: 'rect',
    box: [68.6, 80.1, 16.8, 5.4],
  },
  // The app keys carry the apps' names, which are not translated.
  { id: 'youtube', text: 'YouTube', shape: 'app', box: [12.6, 88.3, 33.5, 3.8] },
  { id: 'netflix', text: 'Netflix', shape: 'app', box: [54.5, 88.3, 33.5, 3.8] },
  { id: 'prime_video', text: 'Prime Video', shape: 'app', box: [12.6, 93.6, 33.5, 3.8] },
  { id: 'google_play', text: 'Google Play', shape: 'app', box: [54.5, 93.6, 33.5, 3.8] },
];

/**
 * The keys `hub_btstack` names that the B25 does not have: other remotes' (the Homatics BIG's, the
 * BuzzTV BT-350's), listed under the picture so that they can be mapped too.
 */
export const OTHER_KEYS: readonly BtKey[] = (
  [
    ['search', 'b25.key_search'],
    ['profile', 'b25.key_profile'],
    ['tv', 'b25.key_tv'],
    ['recall', 'b25.key_recall'],
    ['page_up', 'b25.key_page_up'],
    ['page_down', 'b25.key_page_down'],
    ['rewind', 'b25.key_rewind'],
    ['play_pause', 'b25.key_play_pause'],
    ['fast_forward', 'b25.key_fast_forward'],
    ['stop', 'b25.key_stop'],
    ['record', 'b25.key_record'],
    ['faves', 'b25.key_faves'],
    ['category', 'b25.key_category'],
    ['server', 'b25.key_server'],
    ['vod', 'b25.key_vod'],
    ['series', 'b25.key_series'],
    ['pvr', 'b25.key_pvr'],
  ] as const
).map(([id, nameKey]) => ({ id, nameKey }));

/** Every key `hub_btstack` names: the picture's, then the others. */
export const BT_KEYS: readonly BtKey[] = [...B25_KEYS, ...OTHER_KEYS];

/** The key's name in the user's language, or what is printed on it. */
export function keyName(key: BtKey): string {
  return key.nameKey ? t(key.nameKey) : key.text!;
}

/** The key's name and what it does in the context, for a screen reader. */
export function keyLabel(key: BtKey, state: KeyState, action: string | null): string {
  const name = keyName(key);
  if (state === 'activity') return t('b25.key_from_activity', { key: name });
  if (state === 'unmapped' || !action) return t('b25.key_unmapped', { key: name });
  return t(state === 'mapped' ? 'b25.key_mapped' : 'b25.key_inherited', { key: name, action });
}
