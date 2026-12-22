// The Bluetooth remote page draws the keys of the Homatics B25. A shorter remote of the family
// (the B21) has some of them. A key reaches the Hub by name, from the remote's Bluetooth codes
// (parse_button() in payload/source/hub_btstack/bt_remote.c), the same name whichever remote sent
// it, so a template is only which keys the page shows. The choice is the map's remote.template
// (docs/API.md 6.7: the Hub keeps the map file as it is saved); the B25 is the default and leaves
// the field out.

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

export const B25_TEMPLATES = [
  { id: 'b25', name: 'Homatics B25', keys: B25_KEYS },
  { id: 'b21', name: 'B21', keys: B21_KEYS }
];

export const DEFAULT_B25_TEMPLATE = 'b25';

export function b25TemplateById(id) {
  return B25_TEMPLATES.find(x => x.id === id) || null;
}

// The template a Bluetooth name belongs to ("B21", "Homatics B25"), or null when it names none
export function b25TemplateIdForName(name) {
  const m = /\bB(21|25)\b/i.exec(String(name || ''));
  return m ? `b${m[1]}` : null;
}
