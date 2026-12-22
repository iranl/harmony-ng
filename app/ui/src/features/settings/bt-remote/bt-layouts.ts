import type { MessageKey } from '../../../lib/i18n/index.svelte';
import type { BtKey } from './b25-keys';

export const groups: readonly { label: MessageKey; keys: BtKey[] }[] = [
  {
    label: 'b25.key_power',
    keys: [
      { id: 'power', nameKey: 'b25.key_power' },
      { id: 'input', nameKey: 'b25.key_input' },
    ],
  },
  {
    label: 'command_add.group_navigation',
    keys: [
      { id: 'up', nameKey: 'b25.key_up' },
      { id: 'down', nameKey: 'b25.key_down' },
      { id: 'left', nameKey: 'b25.key_left' },
      { id: 'right', nameKey: 'b25.key_right' },
      { id: 'select', nameKey: 'b25.key_ok' },
      { id: 'back', nameKey: 'b25.key_back' },
      { id: 'home', nameKey: 'b25.key_home' },
      { id: 'settings', nameKey: 'b25.key_settings' },
    ],
  },
  {
    label: 'activity_editor.control_playback',
    keys: [
      { id: 'rewind', nameKey: 'b25.key_rewind' },
      { id: 'play_pause', nameKey: 'b25.key_play_pause' },
      { id: 'fast_forward', nameKey: 'b25.key_fast_forward' },
      { id: 'stop', nameKey: 'b25.key_stop' },
      { id: 'record', nameKey: 'b25.key_record' },
    ],
  },
  {
    label: 'activity_editor.control_volume',
    keys: [
      { id: 'vol_up', nameKey: 'b25.key_vol_up' },
      { id: 'vol_down', nameKey: 'b25.key_vol_down' },
      { id: 'mute', nameKey: 'b25.key_mute' },
    ],
  },
  {
    label: 'activity_editor.control_channels',
    keys: [
      { id: 'ch_up', nameKey: 'b25.key_ch_up' },
      { id: 'ch_down', nameKey: 'b25.key_ch_down' },
      { id: 'page_up', nameKey: 'b25.key_page_up' },
      { id: 'page_down', nameKey: 'b25.key_page_down' },
      { id: 'recall', nameKey: 'b25.key_recall' },
      { id: 'guide', nameKey: 'b25.key_guide' },
      { id: 'info', nameKey: 'b25.key_info' },
      { id: 'tv', nameKey: 'b25.key_tv' },
      { id: 'live_tv', nameKey: 'b25.key_live_tv' },
    ],
  },
  {
    label: 'command_add.group_numbers',
    keys: [
      { id: '1', text: '1' },
      { id: '2', text: '2' },
      { id: '3', text: '3' },
      { id: '4', text: '4' },
      { id: '5', text: '5' },
      { id: '6', text: '6' },
      { id: '7', text: '7' },
      { id: '8', text: '8' },
      { id: '9', text: '9' },
      { id: '0', text: '0' },
    ],
  },
  {
    label: 'b25.colours',
    keys: [
      { id: 'red', nameKey: 'b25.key_red' },
      { id: 'green', nameKey: 'b25.key_green' },
      { id: 'yellow', nameKey: 'b25.key_yellow' },
      { id: 'blue', nameKey: 'b25.key_blue' },
    ],
  },
  {
    label: 'b25.apps',
    keys: [
      { id: 'youtube', text: 'YouTube' },
      { id: 'netflix', text: 'Netflix' },
      { id: 'prime_video', text: 'Prime Video' },
      { id: 'google_play', text: 'Google Play' },
      { id: 'vod', nameKey: 'b25.key_vod' },
      { id: 'series', nameKey: 'b25.key_series' },
      { id: 'pvr', nameKey: 'b25.key_pvr' },
    ],
  },
  {
    label: 'b25.other_keys',
    keys: [
      { id: 'profile', nameKey: 'b25.key_profile' },
      { id: 'assistant', nameKey: 'b25.key_assistant' },
      { id: 'search', nameKey: 'b25.key_search' },
      { id: 'watchlist', nameKey: 'b25.key_watchlist' },
      { id: 'faves', nameKey: 'b25.key_faves' },
      { id: 'category', nameKey: 'b25.key_category' },
      { id: 'server', nameKey: 'b25.key_server' },
    ],
  },
];

export const BT_KEYS = groups.flatMap(({ keys }) => keys);
