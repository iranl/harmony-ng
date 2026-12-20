import type { MessageKey } from '../../../lib/i18n/index.svelte';
import { B25_KEYS, BT_KEYS } from './b25-keys';

const byId = new Map(BT_KEYS.map((key) => [key.id, key]));
// A dash leaves a space (for instance above and below the left arrow).
const row = (ids: string) =>
  ids.split(' ').map((id) => {
    if (id === '-') return null;
    const key = byId.get(id);
    if (!key) throw new Error(id);
    return key;
  });
const pad = ['- up -', 'left select right', '- down -'];
const digits = ['1 2 3', '4 5 6', '7 8 9'];
const colours = 'red green yellow blue';
const apps = ['youtube netflix', 'prime_video google_play'];
const volume = ['vol_up mute ch_up', 'vol_down - ch_down'];

export const pictures = [
  { value: 'b25', label: 'Homatics B25', rows: [] },
  {
    value: 'buzz',
    label: 'BuzzTV BT-350',
    rows: [
      '- input power',
      'faves search server category',
      'tv vod series pvr',
      'settings assistant guide',
      ...pad,
      'back home -',
      'vol_up info ch_up',
      'vol_down recall ch_down',
      'rewind play_pause fast_forward',
      'record stop mute',
      colours,
      ...digits,
      'page_down 0 page_up',
    ].map(row),
  },
  {
    value: 'big',
    label: 'Homatics BIG V2',
    rows: [
      'power - input',
      ...digits,
      'guide 0 info',
      colours,
      'profile assistant settings',
      ...pad,
      'back home tv',
      ...volume,
      ...apps,
    ].map(row),
  },
  {
    value: 'onn',
    label: 'onn / ACEMAX',
    rows: [
      'power - input',
      'profile assistant settings',
      ...pad,
      'back home tv',
      ...volume,
      'youtube netflix',
      '- prime_video',
    ].map(row),
  },
];

export function pictureLayout(model: string) {
  const picture = pictures.find((p) => p.value === model);
  const keys =
    picture?.value === 'b25' ? B25_KEYS : (picture?.rows.flat().filter((k) => k !== null) ?? []);
  const ids = new Set(keys.map((k) => k.id));
  return { picture, keys, remaining: BT_KEYS.filter((k) => !ids.has(k.id)) };
}

function group(label: MessageKey, ids: string) {
  return { label, keys: row(ids).filter((k) => k !== null) };
}

export const groups = [
  group('b25.key_power', 'power input'),
  group('command_add.group_navigation', 'up down left right select back home settings'),
  group('activity_editor.control_playback', 'rewind play_pause fast_forward stop record'),
  group('activity_editor.control_volume', 'vol_up vol_down mute'),
  group(
    'activity_editor.control_channels',
    'ch_up ch_down page_up page_down recall guide info tv live_tv',
  ),
  group('command_add.group_numbers', digits.join(' ') + ' 0'),
  group('b25.colours', colours),
  group('b25.apps', apps.join(' ') + ' vod series pvr'),
  group('b25.other_keys', 'profile assistant search watchlist faves category server'),
];
