// The Bluetooth remote page draws the keys of the Homatics B25. Other remotes of the family have
// some of them, and some send other keys in the same places. A key reaches the Hub by name, from
// the remote's Bluetooth codes (parse_button() in payload/source/hub_btstack/bt_remote.c), the same
// name whichever remote sent it, so a template is only what the picture shows:
// - which of the picture's slots the remote has (the rest are hidden)
// - for a slot, when the remote has another key there: the key's name (the map's key), what is
//   drawn on it (a label or an icon) and its tooltip
// Homatics sells the B25 as the Premium Remote and the B21 as the Standard Remote, each for Android
// TV or Google TV. The Android TV variants have a Watchlist key; the Google TV variants a Profile key
// in its place (as the Onn remote does). Only the Android TV variants are listed: a variant is a new
// entry here once someone has checked what its keys send.
// The choice is the map's remote.template (docs/API.md 6.7: the Hub keeps the map file as it is
// saved); the B25 is the default and leaves the field out. A remote model is a new entry in
// B25_TEMPLATES: no other code changes.

// What the B21 sent to the Hub, key by key (button events of a real remote)
export const B21_KEYS = [
  'power', 'input', 'watchlist', 'assistant', 'settings',
  'up', 'down', 'left', 'right', 'select', 'back', 'home',
  'live_tv', 'vol_up', 'vol_down', 'mute', 'ch_up', 'ch_down',
  'youtube', 'netflix', 'prime_video', 'google_play'
];

// All the page's keys: the B21's, then the number pad, the colour keys, Guide and Info
export const B25_KEYS = [
  ...B21_KEYS,
  'guide', 'info', 'red', 'green', 'yellow', 'blue',
  '1', '2', '3', '4', '5', '6', '7', '8', '9', '0'
];

// A person's silhouette, drawn in the key's colour
export const PROFILE_ICON_SVG =
  '<svg viewBox="0 0 24 24" width="14" height="14" fill="currentColor" aria-hidden="true">' +
  '<circle cx="12" cy="8" r="4"/><path d="M4 21c0-4.4 3.6-8 8-8s8 3.6 8 8z"/></svg>';

// The Onn remote has the B21's layout. Its star, in the B21's Input place, sends Consumer usage
// 0x0186, which the Hub forwards as consumer_0x0186; its profile key, in the Watchlist place,
// sends 0x019C ("profile"); its gear sends 0x009F ("settings"). Its fifth and sixth keys of the
// app row are printed Disney+ and Paramount+, and send what the B21's Prime Video and Google Play
// send.
const ONN_SLOTS = {
  input: { id: 'consumer_0x0186', label: '★', size: '12px', titleKey: 'btn_star', title: 'Star' },
  watchlist: { id: 'profile', icon: PROFILE_ICON_SVG, titleKey: 'btn_profile', title: 'Profile' },
  prime_video: { label: 'Disney+', title: 'Disney+' },
  google_play: { label: 'Paramount+', title: 'Paramount+' }
};

// names: patterns for the Bluetooth name the remote advertises, to pick its template from a scan
export const B25_TEMPLATES = [
  { id: 'b25', name: 'Homatics Premium (B25)', names: [/\bB25\b/i], keys: B25_KEYS, slots: {} },
  { id: 'b21', name: 'Homatics Standard (B21)', names: [/\bB21\b/i], keys: B21_KEYS, slots: {} },
  {
    id: 'onn', name: 'Onn remote', names: [/^Onn[-_ ]?Remote/i],
    keys: B21_KEYS.map(k => ONN_SLOTS[k]?.id || k), slots: ONN_SLOTS
  }
];

export const DEFAULT_B25_TEMPLATE = 'b25';

export function b25TemplateById(id) {
  return B25_TEMPLATES.find(x => x.id === id) || null;
}

// The template a Bluetooth name belongs to ("B21", "Homatics B25", "Onn-Remote"), or null
export function b25TemplateIdForName(name) {
  const n = String(name || '');
  return B25_TEMPLATES.find(x => x.names.some(re => re.test(n)))?.id || null;
}

// What a template puts on one slot of the picture (the slot is the B25 key the picture draws
// there): null when the remote has no key there, else { id, label, icon, size, title, titleKey }
// with only the fields that change what the page draws
export function b25TemplateKeyForSlot(tpl, slot) {
  const o = tpl.slots?.[slot];
  if (o) return { ...o, id: o.id || slot };
  return tpl.keys.includes(slot) ? { id: slot } : null;
}
