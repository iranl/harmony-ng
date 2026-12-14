import { isMatter, rfMatter } from '../../../../web-shared/map_guard.mjs';
// Harmony remote key bindings: a drawing of the remote whose keys are hotspots, with the
// remote's screen in it, and an editor for what each key does per activity and per device.
// The Hub resolves a key press against remote_slotN_map.json (rf_keymap.c
// dispatch_remote_button); resolveBinding() below follows the same order.
import { h } from '../../utils/dom.js';
import { api } from '../../api/index.js';
import { store } from '../../store.js';
import { toast } from '../../components/toast.js';
import { confirm } from '../../components/confirm.js';
import { t } from '../../i18n/index.js';
import { loadRemoteRenderer, setRendererTheme } from '../../remote/remote-renderer.js';
import { defaultBinding } from './remote-key-fallback.js';

const SVG_NS = 'http://www.w3.org/2000/svg';

// Drawing units: traced at 4x from a 160x515 front photo of the remote
const VIEW = { x: 30, y: 0, w: 580, h: 1900 };
const SCREEN = { x: 118, y: 192, w: 398, h: 532 };

const pad = (x, y, w, hgt, r = 12) => ({ rect: [x, y, w, hgt, r] });
const poly = (...pts) => ({ poly: pts });

// The keys the remote sends to the Hub, by the names map_button_code() gives them.
// Ha1..Ha4 (KEY_PROG1..4) run down each column of the 2x2 pad, lights (left) before plugs
// (right): Ha2 is Light 2 and Ha3 is Plug 1, as presses on a Companion showed (2026-12-11).
const KEYS = [
  { id: 'PowerOffActivity', label: 'Off', ...pad(125, 88, 92, 30, 15), text: 'Off', size: 18 },  // i18n-ok: legend printed on the remote
  { id: 'Rewind', ...pad(97, 950, 145, 50), glyph: 'rew' },
  { id: 'Play', ...pad(276, 948, 80, 66, 10), glyph: 'play' },
  { id: 'FastForward', ...pad(392, 950, 143, 50), glyph: 'ff' },
  { id: 'Record', ...pad(97, 1032, 145, 50), glyph: 'rec' },
  { id: 'Pause', ...pad(276, 1018, 80, 66, 10), glyph: 'pause' },
  { id: 'Stop', ...pad(392, 1032, 143, 50), glyph: 'stop' },
  { id: 'Exit', label: 'Exit', ...poly([97, 1112], [270, 1112], [234, 1165], [97, 1165]), text: 'Exit', at: [168, 1139] },  // i18n-ok: legend printed on the remote
  { id: 'Menu', label: 'Menu', ...poly([535, 1112], [362, 1112], [398, 1165], [535, 1165]), text: 'Menu', at: [464, 1139] },  // i18n-ok: legend printed on the remote
  { id: 'VolumeUp', ...poly([95, 1195], [205, 1195], [158, 1298], [95, 1298]), text: 'Vol +', at: [134, 1250] },  // i18n-ok: legend printed on the remote
  { id: 'VolumeDown', ...poly([95, 1306], [158, 1306], [205, 1410], [95, 1410]), text: 'Vol −', at: [134, 1356] },  // i18n-ok: legend printed on the remote
  { id: 'ChannelUp', ...poly([537, 1195], [427, 1195], [474, 1298], [537, 1298]), text: 'Ch +', at: [498, 1250] },  // i18n-ok: legend printed on the remote
  { id: 'ChannelDown', ...poly([537, 1306], [474, 1306], [427, 1410], [537, 1410]), text: 'Ch −', at: [498, 1356] },  // i18n-ok: legend printed on the remote
  { id: 'DirectionUp', ...poly([316, 1300], [252, 1232], [316, 1165], [381, 1232]), glyph: 'up', at: [316, 1200] },
  { id: 'DirectionRight', ...poly([316, 1300], [381, 1232], [446, 1300], [381, 1367]), glyph: 'right', at: [412, 1300] },
  { id: 'DirectionDown', ...poly([316, 1300], [381, 1367], [316, 1435], [252, 1367]), glyph: 'down', at: [316, 1400] },
  { id: 'DirectionLeft', ...poly([316, 1300], [252, 1367], [188, 1300], [252, 1232]), glyph: 'left', at: [220, 1300] },
  { id: 'Select', label: 'OK', circle: [316, 1300, 56], text: 'OK', size: 26 },
  { id: 'VolumeMute', ...poly([97, 1438], [234, 1438], [270, 1490], [97, 1490]), glyph: 'mute', at: [168, 1464] },
  { id: 'Back', ...poly([535, 1438], [398, 1438], [362, 1490], [535, 1490]), glyph: 'back', at: [464, 1464] },
  { id: 'Dvr', label: 'DVR', ...pad(97, 1532, 141, 53, 10), text: 'DVR' },  // i18n-ok: legend printed on the remote
  { id: 'Guide', label: 'Guide', ...pad(247, 1532, 140, 53, 10), text: 'Guide' },  // i18n-ok: legend printed on the remote
  { id: 'Info', label: 'Info', ...pad(396, 1532, 139, 53, 10), text: 'Info' },  // i18n-ok: legend printed on the remote
  { id: 'Red', ...pad(97, 1618, 86, 44), bar: '#ef4444' },
  { id: 'Green', ...pad(215, 1618, 85, 44), bar: '#22c55e' },
  { id: 'Yellow', ...pad(332, 1618, 86, 44), bar: '#facc15' },
  { id: 'Blue', ...pad(450, 1618, 85, 44), bar: '#3b82f6' },
  { id: 'Ha1', ...pad(97, 1690, 145, 52), glyph: 'bulb' },
  { id: 'RockerUp', ...pad(276, 1690, 80, 66, 10), text: '+', size: 30 },
  { id: 'Ha3', ...pad(392, 1690, 143, 52), glyph: 'plug' },
  { id: 'Ha2', ...pad(97, 1772, 145, 52), glyph: 'bulb' },
  { id: 'RockerDown', ...pad(276, 1760, 80, 66, 10), text: '−', size: 30 },
  { id: 'Ha4', ...pad(392, 1772, 143, 52), glyph: 'plug' },
];
// The number pad of the touchscreen remotes: a page of the running activity (a right-to-left
// swipe on its screen, remote_ui_numpad.c). Its keys are the hard keys of the remotes with a
// number pad, bound per activity like the others. Drawn in its own picture below the remote.
const NUMPAD_VIEW = { w: 300, h: 262 };
const numKey = (id, text, i) => ({ id, label: text, ...pad(8 + (i % 3) * 96, 8 + Math.floor(i / 3) * 63, 88, 55, 10), text, size: 26 });
const NUMPAD_KEYS = [
  ...['1', '2', '3', '4', '5', '6', '7', '8', '9'].map((d, i) => numKey(`Number${d}`, d, i)),
  numKey('NumberPlus', '-', 9),
  numKey('Number0', '0', 10),
  numKey('NumberEnter', 'E', 11), // i18n-ok: legend of the Enter key on the remote's number pad
];
// Device command names a number key takes when mapped automatically, compared without case,
// spaces or punctuation: "5", "Number5", "Num 5", "Digit5"... The stock remote's number pad takes
// "-", ".", "*" or NumberPlus for the dash key and Enter, NumberEnter, "#" or ENT for Enter: the
// names a migrated stock config has (the same list as the legacy UI's app_remotes_screen.js)
const NUMPAD_ALIASES = {
  ...Object.fromEntries([...Array(10).keys()].map(n => [`Number${n}`, [String(n), `number${n}`, `num${n}`, `digit${n}`]])),
  NumberEnter: ['numberenter', 'enter', 'ent', '#', 'ok'],
  NumberPlus: ['-', '.', '*', 'numberplus', 'dash', 'minus', 'hyphen', 'plusminus'],
};
// A name made of punctuation only ("-", "#") is kept as it is, trimmed
const normKeyName = (s) => {
  const text = String(s || '').trim().toLowerCase();
  return text.replace(/[^a-z0-9]/g, '') || text;
};
const KEY_BY_ID = Object.fromEntries([...KEYS, ...NUMPAD_KEYS].map(k => [k.id, k]));

// Harmony Smart Keyboard (K400, 0x4024) button layout: top-row activity/nav/media keys,
// transport row, D-pad, and color/channel keys.
const KB_VIEW = { w: 720, h: 660 };
const kbKey = (id, label, x, y, w, hgt, extra = {}) => ({ id, label, ...pad(x, y, w, hgt, 8), text: label, size: 13, ...extra });
const kbRow = (items, x0, y, w, hgt, gap = 4, size = 13) => items.map(([id, label], i) => kbKey(id, label, x0 + i * (w + gap), y, w, hgt, { size }));
const SMART_KEYBOARD_KEYS = [
  // Row 1: Activity & TV/Nav keys (left to right)
  kbKey('Media', 'Media', 24, 20, 72, 42),  // i18n-ok
  kbKey('Home', 'Home', 102, 20, 68, 42),  // i18n-ok
  kbKey('MusicActivity', 'Music', 176, 20, 68, 42),  // i18n-ok
  kbKey('Dvr', 'DVR', 250, 20, 64, 42),  // i18n-ok
  { id: 'Back', ...pad(320, 20, 64, 42, 8), glyph: 'back' },
  kbKey('Search', 'Search', 390, 20, 74, 42),  // i18n-ok
  kbKey('Guide', 'Guide', 470, 20, 70, 42),  // i18n-ok
  kbKey('Menu', 'Menu', 546, 20, 70, 42),  // i18n-ok
  kbKey('Info', 'Info', 622, 20, 74, 42),  // i18n-ok
  // Row 2: Media, Volume & Exit
  kbKey('SkipBackward', 'Prev', 24, 72, 78, 42),  // i18n-ok
  kbKey('PlayPause', 'Play/Pause', 108, 72, 108, 42),  // i18n-ok
  kbKey('SkipForward', 'Next', 222, 72, 78, 42),  // i18n-ok
  { id: 'VolumeMute', ...pad(316, 72, 74, 42, 8), glyph: 'mute' },
  kbKey('VolumeDown', 'Vol −', 396, 72, 82, 42),  // i18n-ok
  kbKey('VolumeUp', 'Vol +', 484, 72, 82, 42),  // i18n-ok
  kbKey('Exit', 'Exit', 582, 72, 114, 42),  // i18n-ok
  // Row 3: Transport
  { id: 'Record', ...pad(24, 124, 104, 42, 8), glyph: 'rec' },
  { id: 'Rewind', ...pad(136, 124, 104, 42, 8), glyph: 'rew' },
  { id: 'Play', ...pad(248, 124, 104, 42, 8), glyph: 'play' },
  { id: 'FastForward', ...pad(360, 124, 104, 42, 8), glyph: 'ff' },
  { id: 'Pause', ...pad(472, 124, 104, 42, 8), glyph: 'pause' },
  { id: 'Stop', ...pad(584, 124, 112, 42, 8), glyph: 'stop' },
  // Row 4: Function keys (Esc, F1..F12, Ins, Del)
  kbKey('Escape', 'Esc', 24, 180, 44, 34, { size: 12 }),  // i18n-ok
  ...kbRow(Array.from({ length: 12 }, (_, i) => [`F${i + 1}`, `F${i + 1}`]), 74, 180, 40, 34, 4, 11),
  kbKey('Insert', 'Ins', 602, 180, 45, 34, { size: 11 }),  // i18n-ok
  kbKey('Delete', 'Del', 651, 180, 45, 34, { size: 11 }),  // i18n-ok
  // Row 5: Number & symbol row (` 1..0 - = PgUp)
  kbKey('Grave', '`', 24, 220, 42, 36, { size: 14 }),
  ...kbRow([...'1234567890'].map(d => [`Number${d}`, d]), 70, 220, 42, 36, 4, 14),
  kbKey('Minus', '-', 530, 220, 42, 36, { size: 14 }),
  kbKey('Equal', '=', 576, 220, 42, 36, { size: 14 }),
  kbKey('UpArrow', 'PgUp', 622, 220, 74, 36, { size: 12 }),  // i18n-ok
  // Row 6: QWERTY top row (Tab Q..P [ ] \)
  kbKey('Tab', 'Tab', 24, 262, 58, 36, { size: 12 }),  // i18n-ok
  ...kbRow([...'QWERTYUIOP'].map(c => [`Key${c}`, c]), 86, 262, 42, 36, 4, 14),
  kbKey('BracketLeft', '[', 546, 262, 42, 36, { size: 14 }),
  kbKey('BracketRight', ']', 592, 262, 42, 36, { size: 14 }),
  kbKey('Backslash', '\\', 638, 262, 58, 36, { size: 14 }),
  // Row 7: QWERTY home row (Caps A..L ; ' Enter)
  kbKey('CapsLock', 'Caps', 24, 304, 68, 36, { size: 12 }),  // i18n-ok
  ...kbRow([...'ASDFGHJKL'].map(c => [`Key${c}`, c]), 96, 304, 42, 36, 4, 14),
  kbKey('Semicolon', ';', 510, 304, 42, 36, { size: 14 }),
  kbKey('Apostrophe', "'", 556, 304, 42, 36, { size: 14 }),
  kbKey('NumberEnter', 'Enter', 602, 304, 94, 36, { size: 12 }),  // i18n-ok
  // Row 8: QWERTY bottom row (Z..M , . / Space PgDn End)
  ...kbRow([...'ZXCVBNM'].map(c => [`Key${c}`, c]), 24, 346, 42, 36, 4, 14),
  kbKey('Comma', ',', 346, 346, 42, 36, { size: 14 }),
  kbKey('Period', '.', 392, 346, 42, 36, { size: 14 }),
  kbKey('Slash', '/', 438, 346, 42, 36, { size: 14 }),
  kbKey('Space', 'Space', 484, 346, 114, 36, { size: 12 }),  // i18n-ok
  kbKey('End', 'End', 602, 346, 45, 36, { size: 11 }),  // i18n-ok
  kbKey('DownArrow', 'PgDn', 651, 346, 45, 36, { size: 11 }),  // i18n-ok
  // Row 9: D-Pad (left) + Channel, Colors & Off (right)
  { id: 'DirectionUp', ...pad(114, 404, 76, 48, 8), glyph: 'up' },
  { id: 'DirectionLeft', ...pad(30, 460, 76, 48, 8), glyph: 'left' },
  kbKey('Select', 'OK', 114, 460, 76, 48, { size: 18 }),
  { id: 'DirectionRight', ...pad(198, 460, 76, 48, 8), glyph: 'right' },
  { id: 'DirectionDown', ...pad(114, 516, 76, 48, 8), glyph: 'down' },
  kbKey('ChannelUp', 'Ch +', 320, 418, 86, 48),  // i18n-ok
  kbKey('ChannelDown', 'Ch −', 320, 480, 86, 48),  // i18n-ok
  { id: 'Red', ...pad(434, 418, 60, 42, 8), bar: '#ef4444' },
  { id: 'Green', ...pad(500, 418, 60, 42, 8), bar: '#22c55e' },
  { id: 'Yellow', ...pad(566, 418, 60, 42, 8), bar: '#facc15' },
  { id: 'Blue', ...pad(632, 418, 64, 42, 8), bar: '#3b82f6' },
  kbKey('PowerOffActivity', 'Off', 434, 480, 262, 48, { size: 16 }),  // i18n-ok
];
SMART_KEYBOARD_KEYS.forEach((k) => { if (!KEY_BY_ID[k.id]) KEY_BY_ID[k.id] = k; });

// Key names as the editor shows them, in the chosen language. Keys whose name is printed on the
// remote (Off, Exit, Menu, OK, DVR, Guide, Info) keep it.
function keyLabel(k) {
  return ({
    Rewind: t('rkey_rewind', 'Rewind'),
    Play: t('play', 'Play'),
    FastForward: t('rkey_fast_forward', 'Fast forward'),
    Record: t('rkey_record', 'Record'),
    Pause: t('pause', 'Pause'),
    Stop: t('stop', 'Stop'),
    VolumeUp: t('rkey_volume_up', 'Volume up'),
    VolumeDown: t('rkey_volume_down', 'Volume down'),
    ChannelUp: t('rkey_channel_up', 'Channel / page up'),
    ChannelDown: t('rkey_channel_down', 'Channel / page down'),
    DirectionUp: t('dir_up', 'Up'),
    DirectionRight: t('dir_right', 'Right'),
    DirectionDown: t('dir_down', 'Down'),
    DirectionLeft: t('dir_left', 'Left'),
    VolumeMute: t('mute', 'Mute'),
    Back: t('back', 'Back'),
    Red: t('color_red', 'Red'),
    Green: t('color_green', 'Green'),
    Yellow: t('color_yellow', 'Yellow'),
    Blue: t('color_blue', 'Blue'),
    Ha1: t('rkey_light_1', 'Light 1'),
    RockerUp: t('rkey_dimmer_up', 'Dimmer +'),
    Ha3: t('rkey_plug_1', 'Plug 1'),
    Ha2: t('rkey_light_2', 'Light 2'),
    RockerDown: t('rkey_dimmer_down', 'Dimmer −'),
    Ha4: t('rkey_plug_2', 'Plug 2'),
    Media: t('rkey_media', 'Media'),
    Home: t('home', 'Home'),
    Search: t('search', 'Search'),
    MusicActivity: t('music_activity_title', 'Music Activity'),
    SkipBackward: t('rkey_prev_track', 'Previous track'),
    PlayPause: t('rkey_play_pause', 'Play / Pause'),
    SkipForward: t('rkey_next_track', 'Next track'),
    UpArrow: t('rkey_page_up', 'Page up'),
    DownArrow: t('rkey_page_down', 'Page down'),
    NumberPlus: t('rkey_number_dash', 'Dash (-)'),
    NumberEnter: t('rkey_number_enter', 'Enter'),
  })[k.id] || k.label;
}
const PHYSICAL_NAV_KEYS = new Set(['Ha1', 'Ha2', 'Ha3', 'Ha4', 'RockerUp', 'RockerDown']);

// The two capacitive keys under the screen stay on the remote
const NAV_KEYS = [
  { id: 'activities', text: 'ACTIVITIES', rect: [110, 848, 142, 45, 4] },  // i18n-ok: legend printed on the remote
  { id: 'devices', text: 'DEVICES', rect: [378, 848, 142, 45, 4] },  // i18n-ok: legend printed on the remote
];

function svg(tag, attrs = {}, children = []) {
  const el = document.createElementNS(SVG_NS, tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === 'text') el.textContent = v;
    else el.setAttribute(k, String(v));
  }
  children.forEach(c => c && el.appendChild(c));
  return el;
}

function keyCenter(k) {
  if (k.at) return k.at;
  if (k.circle) return [k.circle[0], k.circle[1]];
  const [x, y, w, hgt] = k.rect;
  return [x + w / 2, y + hgt / 2];
}

function keyShape(k) {
  if (k.circle) return svg('circle', { cx: k.circle[0], cy: k.circle[1], r: k.circle[2] });
  if (k.poly) return svg('polygon', { points: k.poly.map(p => p.join(',')).join(' '), 'stroke-linejoin': 'round' });
  const [x, y, w, hgt, r] = k.rect;
  return svg('rect', { x, y, width: w, height: hgt, rx: r });
}

// Key legends drawn as shapes, so they look the same in every browser
function glyph(name, cx, cy) {
  const g = svg('g', { class: 'eb-glyph', transform: `translate(${cx} ${cy})` });
  const tri = (dx, s, dir) => svg('polygon', { points: dir > 0 ? `${dx - s},${-s} ${dx + s},0 ${dx - s},${s}` : `${dx + s},${-s} ${dx - s},0 ${dx + s},${s}` });
  const add = (...els) => els.forEach(e => g.appendChild(e));
  switch (name) {
    case 'play': add(tri(2, 11, 1)); break;
    case 'pause': add(svg('rect', { x: -9, y: -11, width: 6, height: 22 }), svg('rect', { x: 3, y: -11, width: 6, height: 22 })); break;
    case 'stop': add(svg('rect', { x: -10, y: -10, width: 20, height: 20, rx: 2 })); break;
    case 'rec': add(svg('circle', { r: 11, class: 'eb-glyph-rec' })); break;
    case 'rew': add(svg('rect', { x: -24, y: -10, width: 4, height: 20 }), tri(-8, 10, -1), tri(10, 10, -1)); break;
    case 'ff': add(tri(-10, 10, 1), tri(8, 10, 1), svg('rect', { x: 20, y: -10, width: 4, height: 20 })); break;
    case 'up': add(svg('polygon', { points: '-12,7 12,7 0,-8' })); break;
    case 'down': add(svg('polygon', { points: '-12,-7 12,-7 0,8' })); break;
    case 'left': add(svg('polygon', { points: '7,-12 7,12 -8,0' })); break;
    case 'right': add(svg('polygon', { points: '-7,-12 -7,12 8,0' })); break;
    case 'mute':
      add(svg('polygon', { points: '-16,-6 -8,-6 2,-15 2,15 -8,6 -16,6' }),
        svg('line', { x1: 8, y1: -9, x2: 22, y2: 9, class: 'eb-glyph-line' }),
        svg('line', { x1: 22, y1: -9, x2: 8, y2: 9, class: 'eb-glyph-line' }));
      break;
    case 'back':
      add(svg('path', { d: 'M -14 -2 H 10 A 9 9 0 0 1 10 16 H -2', class: 'eb-glyph-line' }),
        svg('polygon', { points: '-20,-2 -10,-11 -10,7' }));
      break;
    case 'bulb':
      add(svg('circle', { cy: -6, r: 11, class: 'eb-glyph-line' }),
        svg('rect', { x: -6, y: 7, width: 12, height: 9, rx: 2 }));
      break;
    case 'plug':
      add(svg('rect', { x: -14, y: -14, width: 28, height: 28, rx: 8, class: 'eb-glyph-line' }),
        svg('rect', { x: -7, y: -7, width: 4, height: 9 }),
        svg('rect', { x: 3, y: -7, width: 4, height: 9 }));
      break;
    default: break;
  }
  return g;
}

function keyLegend(k) {
  const [cx, cy] = keyCenter(k);
  if (k.bar) {
    return svg('rect', { x: cx - 26, y: cy - 6, width: 52, height: 12, rx: 6, fill: 'none', stroke: k.bar, 'stroke-width': 4 });
  }
  if (k.glyph) return glyph(k.glyph, cx, cy);
  return svg('text', { x: cx, y: cy, class: 'eb-label', 'font-size': k.size || 20, text: k.text });
}

function actionOf(b) {
  const a = b.action || b.type || '';
  if (a === 'device_cmd' || a === 'command' || (!a && b.command && (b.deviceId || b.targetDevice))) return 'command';
  if (a === 'activity_start' || a === 'change_activity') return 'activity';
  if (a === 'activity_stop' || a === 'poweroff') return 'poweroff';
  if (a === 'help') return 'help';
  return a === 'none' ? 'none' : `unsupported:${a}`;
}

export const RF_SLOT_COUNT = 6; /* the Hub's remote slots (REMOTE_SLOT_MAX) */

export function createButtonEditor() {
  let slot = 1;
  let screenless = false; // the slot's remote has no screen (Companion, Smart Control, Smart Keyboard): no device bindings
  let remoteModel = 'unknown';
  let map = { activities: {}, devices: {} };
  let devices = [];
  let ctx = 'a:-1';
  let selected = 'VolumeUp';
  let dirty = false;
  let loadError = null; // the slot's map could not be read: saving would replace it with what is shown
  let screenView = null; // a screen picked with the ACTIVITIES / DEVICES keys; null follows the context
  let listTop = null;     // the screen's list scrolled this many remote pixels; null opens it on its selection
  let homeSelect = 0;     // an activity on the home page shown
  let shown = { view: '', listTop: 0, homePageSize: 5 };

  const activities = () => (store.get('activities.list') || []).filter(a => String(a.id) !== '-1');
  const deviceById = id => devices.find(d => String(d.id) === String(id));
  const deviceName = id => deviceById(id)?.name || t('device_fallback_name', 'Device {id}', { id });
  const activityName = id => activities().find(a => String(a.id) === String(id))?.name || t('activity_n', 'Activity {id}', { id });
  const ctxKind = () => ctx.slice(0, 1);
  const ctxId = () => ctx.slice(2);
  const ctxName = () => (ctxKind() === 'd' ? deviceName(ctxId()) : ctxId() === '-1' ? t('no_activity', 'No activity') : activityName(ctxId()));

  const matterLabel = b => ['Matter', b.device, b.action.command, b.label].filter(Boolean).join(' · ');
  function matterFor(binding) {
    return rfMatter(api, slot).find(({action}) => action.deviceId === String(binding?.deviceId)
      && action.command === binding?.command && (!binding.commandId || action.commandId === String(binding.commandId)));
  }

  function describe(b) {
    const target = matterFor(b);
    if (target) return matterLabel(target);
    switch (actionOf(b)) {
      case 'command': return `${deviceName(b.deviceId || b.targetDevice)} › ${b.command}`;
      case 'activity': return t('start_activity_name', 'Start {name}', { name: activityName(b.activityId || b.targetActivity || b.deviceId) });
      case 'poweroff': return t('turn_everything_off', 'Turn everything off');
      case 'help': return t('map_action_help', 'Activity Help (Repair)');
      case 'none': return t('binding_nothing', 'Nothing');
      default: return t('binding_unsupported', 'Not supported by the Hub ({action})', { action: b.action || b.type });
    }
  }

  // What a key press does in the current context, and where that comes from
  function resolveBinding(keyId) {
    if (keyId === 'PowerOffActivity') return { source: 'fixed', text: t('turn_everything_off', 'Turn everything off') };
    const acts = map.activities || {};
    if (ctxKind() === 'd') {
      const own = map.devices?.[ctxId()]?.[keyId];
      if (own?.command) return { source: 'here', binding: own, text: `${deviceName(ctxId())} › ${own.command}` };
      const same = sameNameCommand(ctxId(), keyId);
      if (same) return { source: 'name', text: `${deviceName(ctxId())} › ${same}` };
      return { source: 'none', text: t('binding_nothing', 'Nothing') };
    }
    const ownEntry = acts[ctxId()];
    const own = ownEntry?.[keyId];
    // A key bound to something that is not a binding (null in a hand-edited map) stops the Hub
    // there: it sends nothing and does not look at the defaults
    if (ctxId() !== '-1' && ownEntry && Object.hasOwn(ownEntry, keyId) && !(own && typeof own === 'object')) {
      return { source: 'none', text: t('binding_nothing', 'Nothing') };
    }
    if (own && ctxId() !== '-1') return { source: 'here', binding: own, text: describe(own) };
    const def = defaultBinding(acts, keyId);
    if (def) return { source: ctxId() === '-1' && acts['-1'] ? 'here' : 'default', binding: def, text: describe(def) };
    return { source: 'none', text: t('binding_nothing', 'Nothing') };
  }

  // The device's command named like the key, which the Hub sends when nothing is bound
  function sameNameCommand(devId, keyId) {
    const cmd = (deviceById(devId)?.commands || []).find(c => (c.name || c).toLowerCase() === keyId.toLowerCase());
    return cmd ? (cmd.name || cmd) : null;
  }

  function setBinding(keyId, binding) {
    const kind = ctxKind() === 'd' ? 'devices' : 'activities';
    map[kind] = map[kind] || {};
    const entry = (map[kind][ctxId()] = map[kind][ctxId()] || {});
    if (binding) entry[keyId] = binding;
    else delete entry[keyId];
    // An empty entry would count as an activity entry for the Hub's fallback (and bind nothing)
    if (!Object.keys(entry).length) delete map[kind][ctxId()];
    dirty = true;
    refresh();
  }

  // ── Picture ──
  const hotspots = {};
  const picture = svg('svg', {
    viewBox: `${VIEW.x} ${VIEW.y} ${VIEW.w} ${VIEW.h}`,
    class: 'eb-svg',
    role: 'group',
    'aria-label': t('harmony_remote_keys', 'Harmony remote keys'),
  }, [
    svg('rect', { x: 40, y: 10, width: 560, height: 1880, rx: 130, class: 'eb-body' }),
    svg('rect', { x: SCREEN.x - 4, y: SCREEN.y - 4, width: SCREEN.w + 8, height: SCREEN.h + 8, rx: 6, class: 'eb-screen' }),
  ]);
  // Harmony Smart Keyboard button layout
  const kbHotspots = {};
  const kbPicture = svg('svg', {
    viewBox: `0 0 ${KB_VIEW.w} ${KB_VIEW.h}`,
    class: 'eb-svg',
    role: 'group',
    'aria-label': t('smart_keyboard_keys', 'Harmony Smart Keyboard keys'),
  }, [
    svg('rect', { x: 8, y: 8, width: KB_VIEW.w - 16, height: KB_VIEW.h - 16, rx: 20, class: 'eb-body' }),
  ]);
  const addHotspotTo = (k, parent, targetMap) => {
    const g = svg('g', { class: 'eb-key', tabindex: 0, role: 'button', 'data-key': k.id }, [keyShape(k), keyLegend(k)]);
    const title = svg('title');
    g.appendChild(title);
    g.addEventListener('click', () => select(k.id));
    g.addEventListener('keydown', (e) => {
      if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); select(k.id); }
    });
    targetMap[k.id] = { g, title };
    parent.appendChild(g);
  };
  KEYS.forEach(k => addHotspotTo(k, picture, hotspots));
  SMART_KEYBOARD_KEYS.forEach(k => addHotspotTo(k, kbPicture, kbHotspots));
  const kbWrap = h('div', { className: 'eb-picture eb-smart-keyboard', style: { aspectRatio: `${KB_VIEW.w} / ${KB_VIEW.h}`, display: 'none' } }, [kbPicture]);

  // The number pad, shown for a touchscreen remote and an activity (the pad is one of its pages)
  const numpadPicture = svg('svg', {
    viewBox: `0 0 ${NUMPAD_VIEW.w} ${NUMPAD_VIEW.h}`,
    class: 'eb-numpad-svg',
    role: 'group',
    'aria-label': t('numpad_title', 'Number pad'),
  });
  NUMPAD_KEYS.forEach(k => addHotspotTo(k, numpadPicture, hotspots));
  // The device the automatic mapping binds the pad to: the activity's devices with digits first
  const numpadDevSelect = h('select', {
    className: 'form-select',
    'aria-label': t('numpad_device', 'Device for the number keys'),
    style: { width: 'auto' },
  });
  let numpadDevCtx = '';
  const numpadAutoBtn = h('button', {
    className: 'btn btn-secondary btn-sm',
    text: t('numpad_auto', 'Map automatically'),
    onclick: () => autoMapNumpad(),
  });
  const numpadWrap = h('div', { className: 'eb-numpad' }, [
    h('div', { className: 'eb-numpad-head' }, [h('strong', { text: t('numpad_title', 'Number pad') }), numpadDevSelect, numpadAutoBtn]),
    h('p', { className: 'text-dim eb-hint', text: t('numpad_hint', 'On the remote, swipe left on the activity screen to open it.') }),
    numpadPicture,
  ]);
  const numpadShown = () => !screenless && ctxKind() === 'a' && ctxId() !== '-1';

  // The command of a device for a number key: the first alias it has, in the order of the list
  // (as the legacy UI)
  function numpadCommand(dev, keyId) {
    const names = (dev?.commands || []).map(c => c.name || c);
    for (const alias of NUMPAD_ALIASES[keyId]) {
      const name = names.find(n => normKeyName(n) === alias);
      if (name) return name;
    }
    return undefined;
  }

  // The devices with commands for 1 and 0: the activity's own first, in its order, then the others
  function numpadDevices() {
    const act = activities().find(a => String(a.id) === ctxId());
    const order = [...new Set([...(act?.deviceIds || []).map(String), ...devices.map(d => String(d.id))])];
    return order.filter(id => numpadCommand(deviceById(id), 'Number1') && numpadCommand(deviceById(id), 'Number0'));
  }

  // The default choice: the device most of the activity's number keys are bound to, else the first
  // device of the activity with digits
  function numpadDefaultDevice(ids) {
    const uses = {};
    NUMPAD_KEYS.forEach((k) => {
      const b = ownBinding(k.id);
      // any shape of a command binding: "command" or "device_cmd" (legacy Companion editor),
      // the device as deviceId or targetDevice, as the Hub reads it (rf_keymap.c)
      const id = b && actionOf(b) === 'command' ? String(b.deviceId || b.targetDevice || '') : '';
      if (ids.includes(id)) uses[id] = (uses[id] || 0) + 1;
    });
    const most = Object.keys(uses).sort((a, b) => uses[b] - uses[a] || ids.indexOf(a) - ids.indexOf(b))[0];
    return most || ids[0] || '';
  }

  // Fills the device select for the current activity; keeps the user's choice while it stays there
  function refreshNumpadDevices() {
    if (!numpadShown()) return;
    const ids = numpadDevices();
    const keep = numpadDevCtx === ctxId() && ids.includes(numpadDevSelect.value) ? numpadDevSelect.value : '';
    numpadDevSelect.replaceChildren(...ids.map(id => h('option', { value: id, text: deviceName(id) })));
    numpadDevSelect.value = keep || numpadDefaultDevice(ids);
    numpadDevSelect.style.display = ids.length ? '' : 'none';
    numpadDevCtx = ctxId();
  }

  // Binds the number keys of the current activity that have no binding of their own to the
  // commands named like them of the device chosen beside the button
  function autoMapNumpad() {
    const devId = numpadDevices().includes(numpadDevSelect.value) ? numpadDevSelect.value : '';
    if (!devId) {
      toast.error(t('numpad_auto_none', 'No device has commands for the number keys.'));
      return;
    }
    let count = 0;
    NUMPAD_KEYS.forEach((k) => {
      const command = numpadCommand(deviceById(devId), k.id);
      if (!command || ownBinding(k.id)) return;
      map.activities[ctxId()] = map.activities[ctxId()] || {};
      map.activities[ctxId()][k.id] = { type: 'command', action: 'device_cmd', deviceId: devId, command };
      count++;
    });
    if (count) dirty = true;
    refresh();
    // nothing new (every key had a binding already) is no success
    (count ? toast.success : toast.info).call(toast,
      t('numpad_auto_done', '{count} number keys mapped to {device}.', { count, device: deviceName(devId) }));
  }
  NAV_KEYS.forEach((k) => {
    const [x, y, w, hgt, r] = k.rect;
    const g = svg('g', { class: 'eb-nav', tabindex: 0, role: 'button' }, [
      svg('rect', { x, y, width: w, height: hgt, rx: r }),
      svg('text', { x: x + w / 2, y: y + hgt / 2, class: 'eb-label', 'font-size': 17, text: k.text }),
      svg('title', { text: k.id === 'activities'
        ? t('remote_nav_activities_tip', "Shows the remote's activities screen; this key stays on the remote")
        : t('remote_nav_devices_tip', "Shows the remote's devices screen; this key stays on the remote") }),
    ]);
    g.addEventListener('click', () => { screenView = k.id; showScreen(); });
    picture.appendChild(g);
  });

  const screenCanvas = h('canvas', {
    width: 240,
    height: 320,
    className: 'eb-canvas',
    style: {
      left: `${((SCREEN.x - VIEW.x) / VIEW.w) * 100}%`,
      top: `${((SCREEN.y - VIEW.y) / VIEW.h) * 100}%`,
      width: `${(SCREEN.w / VIEW.w) * 100}%`,
      height: `${(SCREEN.h / VIEW.h) * 100}%`,
    },
  });
  const pictureWrap = h('div', { className: 'eb-picture', style: { aspectRatio: `${VIEW.w} / ${VIEW.h}` } }, [picture, screenCanvas]);

  // The screen works like the remote's: tapping an activity or a device shows its screen and
  // edits its bindings; the wheel scrolls a list or turns the home page
  const screenPoint = (e) => {
    const r = screenCanvas.getBoundingClientRect();
    return [(e.clientX - r.left) * 240 / r.width, (e.clientY - r.top) * 320 / r.height];
  };
  function openHit(hit) {
    let next = null;
    if (hit?.activity) {
      const a = activities().find(act => loadedPreview?.remoteActivityId(act.id) === hit.activity);
      if (a) next = `a:${a.id}`;
    } else if (hit && hit.device >= 0 && devices[hit.device]) {
      next = `d:${devices[hit.device].id}`;
    }
    if (!next) return;
    ctx = next;
    ctxSelect.value = ctx;
    screenView = null;
    refresh();
    showScreen();
  }
  screenCanvas.addEventListener('click', (e) => {
    const [x, y] = screenPoint(e);
    drawScreen(({ preview, module }) => openHit(preview.hitTest(module, x, y)));
  });
  screenCanvas.addEventListener('mousemove', async (e) => {
    const renderer = await loadRemoteRenderer();
    if (!renderer) return;
    const [x, y] = screenPoint(e);
    const hit = renderer.preview.hitTest(renderer.module, x, y);
    if (hit === undefined) { drawScreen(); return; } // the icon thumbnails used the module since
    screenCanvas.style.cursor = hit ? 'pointer' : '';
  });
  let wheelTurn = 0;
  screenCanvas.addEventListener('wheel', (e) => {
    const step = e.deltaMode === 1 ? 16 : e.deltaMode === 2 ? 280 : 1; // lines, pages, pixels
    const dy = e.deltaY * step * 320 / screenCanvas.getBoundingClientRect().height;
    if (shown.view === 'activities') {
      const count = activities().length, size = shown.homePageSize;
      wheelTurn += dy;
      if (Math.abs(wheelTurn) < 40) { e.preventDefault(); return; }
      const page = Math.floor(homeSelect / size) + Math.sign(wheelTurn);
      wheelTurn = 0;
      if (page < 0 || page * size >= count) return;
      e.preventDefault();
      homeSelect = page * size;
      drawScreen();
    } else if (['commands', 'devices', 'device'].includes(shown.view)) {
      e.preventDefault();
      listTop = Math.max(0, shown.listTop + dy);
      drawScreen();
    }
  }, { passive: false });

  // ── Header: context, save ──
  const ctxSelect = h('select', {
    className: 'form-select',
    'aria-label': t('bindings_for', 'Bindings for'),
    onchange: () => { ctx = ctxSelect.value; screenView = null; refresh(); showScreen(); },
  });
  const dirtyBadge = h('span', { className: 'badge badge-accent', text: t('unsaved_changes', 'Unsaved changes'), style: { display: 'none' } });
  const revertBtn = h('button', {
    className: 'btn btn-secondary btn-sm',
    text: t('revert', 'Revert'),
    onclick: () => load(slot),
  });
  const clearBtn = h('button', {
    className: 'btn btn-danger btn-sm',
    text: t('clear_remote_map_btn', 'Clear Map'),
    onclick: async () => {
      const ok = await confirm.ask({
        title: t('clear_remote_mappings', 'Clear Remote Mappings'),
        message: t('clear_slot_mappings_confirm', 'Clear all button mappings of Remote Slot {slot}? The Hub keeps its map until you save; Revert brings it back.', { slot }),
        danger: true,
      });
      if (!ok) return;
      // Only the draft: Save to Hub writes it, Revert brings the Hub's map back
      map = { activities: {}, devices: {} };
      dirty = true;
      refresh();
      showScreen();
    },
  });
  const copyFrom = h('select', {
    className: 'form-select',
    'aria-label': t('copy_from', 'Copy from'),
    style: { width: 'auto' },
    onchange: () => refresh(),
  });
  const otherSlot = () => Number(copyFrom.value);
  const copyBtn = h('button', {
    className: 'btn btn-secondary btn-sm',
    onclick: async () => {
      const from = otherSlot();
      const ok = await confirm.ask({
        title: t('copy_remote_mappings', 'Copy Remote Mappings'),
        message: t('copy_slot_mappings_confirm', 'Copy all button mappings from Slot {from} to Slot {to}? Any existing mappings on Slot {to} will be overwritten.', { from, to: slot }),
        danger: true,
      });
      if (!ok) return;
      try {
        await api.copyRFMapping(from, slot);
        toast.success(t('copied_slot_mappings', 'Copied mappings from Slot {from} to Slot {to}', { from, to: slot }));
        load(slot);
      } catch (e) {
        toast.error(e.message);
      }
    },
  });
  const saveBtn = h('button', {
    className: 'btn btn-primary btn-sm',
    text: t('save_to_hub', 'Save to Hub'),
    onclick: async () => {
      if (loadError) {
        toast.error(t('keymap_not_saved_not_loaded', "Not saved: the Hub's key map was not loaded ({error}). Press Revert to load it again.", { error: loadError }));
        return;
      }
      try {
        await api.saveRFMapping(map, slot);
        dirty = false;
        refresh();
        toast.success(t('keymap_saved_next_press', 'Saved. The Hub uses the new bindings from the next key press.'));
      } catch (e) {
        toast.error(e.message);
      }
    },
  });
  const title = h('h4', { className: 'card-title', text: t('buttons_title', 'Buttons') });

  // ── Theme and home layout: the remote's look, which the Hub sets in its settings push ──
  let physicalNavEnabled = false;

  const themeSelect = h('select', {
    className: 'form-select',
    'aria-label': t('remote_theme', 'Remote theme'),
    onchange: () => setTheme(themeSelect.value),
  });
  const layoutSelect = h('select', {
    className: 'form-select',
    'aria-label': t('home_layout', 'Home layout'),
    onchange: () => sendRemoteSetting({ layout: layoutSelect.value }, t('home_layout', 'Home layout')).then(() => showScreen()),
  }, [
    h('option', { value: 'theme', text: t('layout_theme_default', "The theme's") }),
    h('option', { value: 'list', text: t('layout_list', 'List') }),
    h('option', { value: 'grid', text: t('layout_grid', 'Grid') }),
    h('option', { value: 'carousel', text: t('layout_carousel', 'Carousel') }),
  ]);
  function updateLayoutOptions() {
    if (physicalNavEnabled) {
      layoutSelect.replaceChildren(h('option', { value: 'list', text: t('layout_list', 'List') }));
      layoutSelect.value = 'list';
      layoutSelect.disabled = true;
    } else {
      layoutSelect.disabled = false;
      layoutSelect.replaceChildren(
        h('option', { value: 'theme', text: t('layout_theme_default', "The theme's") }),
        h('option', { value: 'list', text: t('layout_list', 'List') }),
        h('option', { value: 'grid', text: t('layout_grid', 'Grid') }),
        h('option', { value: 'carousel', text: t('layout_carousel', 'Carousel') })
      );
    }
  }
  const physicalNavSelect = h('select', {
    className: 'form-select',
    'aria-label': t('physical_button_navigation', 'Physical button navigation'),
    onchange: async () => {
      const enabled = physicalNavSelect.value === '1';
      physicalNavEnabled = enabled;
      updateLayoutOptions();
      const change = { physical_nav: enabled ? 1 : 0, physicalNavEnabled: enabled };
      if (enabled) change.layout = 'list';
      await sendRemoteSetting(change, t('physical_button_navigation', 'Physical button navigation'));
      refresh();
      showScreen();
    },
  }, [
    h('option', { value: '0', text: t('disabled', 'Disabled') }),
    h('option', { value: '1', text: t('physical_nav_enabled_list', 'Enabled (Locks layout to List)') }),
  ]);

  const remoteConfigPath = () => `/api/rf/remote-config?slot=${slot}`;
  async function loadTheme() {
    const renderer = await loadRemoteRenderer();
    if (!renderer) return;
    const [list, cfg] = await Promise.all([renderer.preview.themeList(), api.request(remoteConfigPath()).catch(() => null)]);
    themeSelect.replaceChildren(...list.map(th => h('option', { value: th.id, text: th.name })));
    themeSelect.value = list.some(th => th.id === cfg?.theme) ? cfg.theme : 'classic';
    physicalNavEnabled = Boolean(cfg?.physicalNavEnabled || cfg?.physical_nav);
    physicalNavSelect.value = physicalNavEnabled ? '1' : '0';
    updateLayoutOptions();
    if (!physicalNavEnabled) {
      layoutSelect.value = ['list', 'grid', 'carousel'].includes(cfg?.layout) ? cfg.layout : 'theme';
    }
    await setRendererTheme(renderer, themeSelect.value);
    drawScreen();
  }
  async function sendRemoteSetting(change, label) {
    try {
      // The Hub rebuilds the remote's settings from the whole object
      const cfg = await api.request(remoteConfigPath());
      await api.request(remoteConfigPath(), { method: 'POST', body: JSON.stringify({ ...cfg, ...change, slot }) });
      toast.success(t('setting_sent_to_remote', '{setting} sent to the remote.', { setting: label }));
    } catch (e) {
      toast.error(e.message);
    }
  }
  async function setTheme(name) {
    await sendRemoteSetting({ theme: name }, t('theme_lbl', 'Theme'));
    const renderer = await loadRemoteRenderer();
    if (renderer) await setRendererTheme(renderer, name);
    drawScreen();
  }

  // ── Inspector: the selected key ──
  const keyPanel = h('div', { className: 'eb-key-panel' });

  function ctxOptions() {
    const opt = (value, text) => h('option', { value, text });
    return [
      h('optgroup', { label: t('activities', 'Activities') }, [
        ...activities().map(a => opt(`a:${a.id}`, a.name)),
        opt('a:-1', t('ctx_no_activity_defaults', 'No activity (defaults for all activities)')),
      ]),
      ...(screenless ? [] : [h('optgroup', { label: t('ctx_devices_on_remote', 'Devices (on the remote\'s Devices screen)') }, devices.map(d => opt(`d:${d.id}`, d.name)))]),
    ];
  }

  function sourceBadge(source) {
    const [cls, text] = {
      here: ['badge-success', ctxKind() === 'd' ? t('source_this_device', 'This device') : ctxId() === '-1' ? t('source_default', 'Default') : t('source_this_activity', 'This activity')],
      default: ['badge-accent', t('source_inherited', 'Inherited')],
      name: ['badge-accent', t('source_same_name', 'Same name')],
      fixed: ['', t('source_fixed', 'Fixed')],
      none: ['', t('source_unbound', 'Unbound')],
    }[source];
    return h('span', { className: `badge ${cls}`, text });
  }

  function commandOptions(dev, current) {
    return sortedCommands(dev).map(c => h('option', { value: c, text: c, selected: c === current }));
  }

  function sortedCommands(dev) {
    return (dev?.commands || []).map(c => c.name || c).sort((a, b) => a.localeCompare(b, undefined, { sensitivity: 'base' }));
  }

  // A first device command for a key: the current binding's, else the first device in the
  // activity (then any device) with a command named like the key, else the device this
  // activity's other keys use most
  function suggestCommand(keyId, binding) {
    if (binding?.command) return { deviceId: String(binding.deviceId || binding.targetDevice), command: binding.command };
    const act = activities().find(a => String(a.id) === ctxId());
    const order = [...(act?.deviceIds || []).map(String), ...devices.map(d => String(d.id))];
    const uses = {};
    Object.values(map.activities?.[ctxId()] || {}).forEach((b) => {
      if (b?.deviceId) uses[b.deviceId] = (uses[b.deviceId] || 0) + 1;
    });
    const mostUsed = Object.keys(uses).sort((a, b) => uses[b] - uses[a])[0];
    const devId = order.find(id => sameNameCommand(id, keyId)) || mostUsed || order[0] || '';
    return { deviceId: devId, command: sameNameCommand(devId, keyId) || sortedCommands(deviceById(devId))[0] || '' };
  }

  // The binding the current activity or device sets for a key itself
  function ownBinding(keyId) {
    return ctxKind() === 'd' ? map.devices?.[ctxId()]?.[keyId] : map.activities?.[ctxId()]?.[keyId];
  }

  // What a key falls back to once its own binding is removed
  function inheritedText(keyId) {
    if (ctxKind() === 'd') {
      const same = sameNameCommand(ctxId(), keyId);
      return same ? `${deviceName(ctxId())} › ${same}` : null;
    }
    if (ctxId() === '-1') return null;
    const def = defaultBinding(map.activities || {}, keyId);
    return def ? describe(def) : null;
  }

  function renderKeyPanel() {
    const k = KEY_BY_ID[selected];
    const r = resolveBinding(selected);
    const rows = [
      h('div', { className: 'eb-key-head' }, [h('strong', { text: keyLabel(k) }), h('code', { text: k.id }), sourceBadge(r.source)]),
      h('p', { className: `eb-key-now${r.source === 'default' || r.source === 'name' ? ' eb-inherited' : ''}`, text: r.text }),
    ];
    if (r.source === 'default') {
      rows.push(h('p', { className: 'text-dim eb-hint', text: t('inherited_from_defaults_hint', 'Inherited from the default bindings. Set a binding to override it here.') }));
    } else if (r.source === 'name') {
      rows.push(h('p', { className: 'text-dim eb-hint', text: t('inherited_same_name_hint', 'Inherited: the Hub sends the device\'s command of the same name. Set a binding to override it.') }));
    }
    if (r.source === 'fixed') {
      rows.push(h('p', { className: 'text-dim eb-hint', text: t('power_off_key_fixed_hint', 'The Hub always turns everything off for this key.') }));
      keyPanel.replaceChildren(...rows);
      return;
    }

    const isDevice = ctxKind() === 'd';
    const isDefaults = !isDevice && ctxId() === '-1';
    const own = isDevice ? map.devices?.[ctxId()]?.[selected] : map.activities?.[ctxId()]?.[selected];
    const buttons = isDevice ? [] : rfMatter(api, slot);
    const chosen = buttons.findIndex(b => b.action.deviceId === String(own?.deviceId) && b.action.command === own?.command
      && (!own.commandId || b.action.commandId === String(own.commandId)));
    const mode = chosen >= 0 ? 'matter:' + chosen : own ? (isDevice ? 'command' : actionOf(own)) : (isDefaults ? 'none' : 'inherit');

    const fallback = isDevice ? sameNameCommand(ctxId(), selected) : (isDefaults ? null : defaultBinding(map.activities || {}, selected));
    const modes = isDevice
      ? [['inherit', fallback ? t('mode_same_name_command', 'Use the command of the same name ({command})', { command: fallback }) : t('mode_same_name_none', 'Use the command of the same name (none)')], ['command', t('mode_send_command', 'Send a command')]]
      : [
        ...(isDefaults ? [] : [['inherit', fallback ? t('mode_use_default', 'Use the default ({binding})', { binding: describe(fallback) }) : t('mode_use_default_nothing', 'Use the default (nothing)')]]),
        ['command', t('mode_send_device_command', 'Send a device command')],
        ...buttons.map((b, i) => ['matter:' + i, matterLabel(b)]),
        ['activity', t('mode_start_activity', 'Start an activity')],
        ['poweroff', t('turn_everything_off', 'Turn everything off')],
        ['help', t('map_action_help', 'Activity Help (Repair)')],
        ['none', isDefaults ? t('binding_nothing', 'Nothing') : t('mode_nothing_ignore_default', 'Nothing (ignore the default)')],
      ];
    if (mode.startsWith('unsupported:')) modes.push([mode, describe(own)]);

    const modeSelect = h('select', {
      className: 'form-select',
      'aria-label': t('when_key_pressed', 'When {key} is pressed', { key: keyLabel(k) }),
      onchange: () => {
        const m = modeSelect.value;
        if (m === 'inherit' || (m === 'none' && isDefaults)) setBinding(selected, null);
        else if (m.startsWith('matter:')) {
          const target = buttons[Number(m.slice(7))];
          if (target && matterFor(target.action)) setBinding(selected, target.action);
        }
        else if (m === 'command') {
          const s = isDevice
            ? { deviceId: ctxId(), command: sameNameCommand(ctxId(), selected) || sortedCommands(deviceById(ctxId()))[0] || '' }
            : suggestCommand(selected, chosen < 0 ? own : null);
          setBinding(selected, { type: 'command', action: 'device_cmd', deviceId: s.deviceId, command: s.command });
        } else if (m === 'activity') {
          setBinding(selected, { type: 'activity_start', action: 'activity_start', activityId: String(activities()[0]?.id || '') });
        } else if (m === 'poweroff') setBinding(selected, { type: 'activity_stop', action: 'activity_stop' });
        else if (m === 'help') setBinding(selected, { type: 'help', action: 'help' });
        else if (m === 'none') setBinding(selected, { type: 'none', action: 'none' });
      },
    }, modes.map(([v, text]) => h('option', { value: v, text, selected: v === mode })));

    rows.push(h('label', { className: 'eb-field' }, [h('span', { text: isDevice ? t('when_pressed_on', 'When pressed on {name}', { name: ctxName() }) : t('when_pressed_in', 'When pressed in {name}', { name: ctxName() }) }), modeSelect]));

    if (mode === 'command') {
      const devId = isDevice ? ctxId() : String(own.deviceId || own.targetDevice || '');
      const update = (patch) => setBinding(selected, { type: 'command', action: 'device_cmd', deviceId: devId, command: own.command, ...patch });
      if (!isDevice) {
        const act = activities().find(a => String(a.id) === ctxId());
        const inAct = new Set((act?.deviceIds || []).map(String));
        const devOpt = d => h('option', { value: String(d.id), text: d.name, selected: String(d.id) === devId });
        const devSelect = h('select', {
          className: 'form-select',
          'aria-label': t('device', 'Device'),
          onchange: () => {
            const dev = deviceById(devSelect.value);
            const keep = dev?.commands?.some(c => (c.name || c) === own.command) ? own.command : null;
            update({ deviceId: devSelect.value, command: keep || sameNameCommand(devSelect.value, selected) || sortedCommands(dev)[0] || '' });
          },
        }, inAct.size
          ? [h('optgroup', { label: t('devices_in_ctx', 'In {name}', { name: ctxName() }) }, devices.filter(d => inAct.has(String(d.id))).map(devOpt)),
            h('optgroup', { label: t('other_devices', 'Other devices') }, devices.filter(d => !inAct.has(String(d.id))).map(devOpt))]
          : devices.map(devOpt));
        rows.push(h('label', { className: 'eb-field' }, [h('span', { text: t('device', 'Device') }), devSelect]));
      }
      const cmdSelect = h('select', {
        className: 'form-select',
        'aria-label': t('command_label', 'Command'),
        onchange: () => update({ command: cmdSelect.value }),
      }, commandOptions(deviceById(devId), own.command));
      rows.push(h('label', { className: 'eb-field' }, [h('span', { text: t('command_label', 'Command') }), cmdSelect]));
    } else if (mode === 'activity') {
      const actSelect = h('select', {
        className: 'form-select',
        'aria-label': t('activity', 'Activity'),
        onchange: () => setBinding(selected, { type: 'activity_start', action: 'activity_start', activityId: actSelect.value }),
      }, activities().map(a => h('option', { value: String(a.id), text: a.name, selected: String(a.id) === String(own.activityId || own.targetActivity) })));
      rows.push(h('label', { className: 'eb-field' }, [h('span', { text: t('activity', 'Activity') }), actSelect]));
    }
    if (physicalNavEnabled && PHYSICAL_NAV_KEYS.has(selected)) {
      const rows = [
        h('div', { className: 'eb-key-head' }, [h('strong', { text: keyLabel(k) }), h('code', { text: k.id }), h('span', { className: 'badge badge-accent', text: t('physical_nav_badge', 'Physical Nav') })]),
        h('p', { className: 'text-dim eb-hint', style: { marginTop: '10px' }, text: t('physical_nav_reserved_hint', 'Reserved for physical screen navigation (Select / Back / Up / Down / Tab) on the remote. Cannot be mapped when physical button navigation is enabled.') })
      ];
      keyPanel.replaceChildren(...rows);
      return;
    }

    if (own) {
      const after = inheritedText(selected);
      rows.push(h('div', { className: 'eb-remove-row' }, [
        h('button', { className: 'btn btn-secondary btn-sm', text: t('remove_binding', 'Remove binding'), onclick: () => setBinding(selected, null) }),
        h('span', { className: 'text-dim', text: after ? t('then_inherits', 'Then inherits {binding}', { binding: after }) : t('then_does_nothing', 'Then does nothing') }),
      ]));
    }
    keyPanel.replaceChildren(...rows);
  }

  function refresh() {
    title.textContent = t('buttons_slot_title', 'Buttons (Slot {slot})', { slot });
    const keep = Number(copyFrom.value);
    copyFrom.replaceChildren(...Array.from({ length: RF_SLOT_COUNT }, (_, i) => i + 1).filter(n => n !== slot)
      .map(n => h('option', { value: String(n), text: t('slot_n', 'Slot {n}', { n }) })));
    if (keep && keep !== slot) copyFrom.value = String(keep);
    const copyLabel = t('copy_from_slot', 'Copy from Slot {slot}', { slot: otherSlot() });
    copyBtn.textContent = `📋 ${copyLabel}`;
    dirtyBadge.style.display = dirty ? '' : 'none';
    const isKb = remoteModel === 'smart_keyboard';
    pictureWrap.style.display = isKb ? 'none' : '';
    kbWrap.style.display = isKb ? '' : 'none';
    numpadWrap.style.display = (!isKb && numpadShown()) ? '' : 'none';
    refreshNumpadDevices();
    // A number key selected for an activity stays selected only while the pad is shown
    if ((!numpadShown() || isKb) && NUMPAD_KEYS.some(k => k.id === selected)) selected = 'VolumeUp';
    const activeHotspots = isKb ? SMART_KEYBOARD_KEYS.map(k => [k, kbHotspots[k.id]]) : [...KEYS, ...NUMPAD_KEYS].map(k => [k, hotspots[k.id]]);
    activeHotspots.forEach(([k, spot]) => {
      const isReserved = !isKb && physicalNavEnabled && PHYSICAL_NAV_KEYS.has(k.id);
      const r = resolveBinding(k.id);
      const { g, title: tip } = spot;
      if (isReserved) {
        const reserved = t('key_reserved_physical_nav', '{key}: Reserved for physical screen navigation', { key: keyLabel(k) });
        g.setAttribute('class', `eb-key eb-disabled eb-nav-reserved${k.id === selected ? ' eb-selected' : ''}`);
        g.setAttribute('aria-label', reserved);
        g.setAttribute('aria-disabled', 'true');
        tip.textContent = reserved;
      } else {
        g.removeAttribute('aria-disabled');
        g.setAttribute('class', `eb-key eb-${r.source}${k.id === selected ? ' eb-selected' : ''}`);
        g.setAttribute('aria-label', `${keyLabel(k)}: ${r.text}`);
        tip.textContent = `${keyLabel(k)}: ${r.text}`;
      }
    });
    renderKeyPanel();
  }

  function select(keyId) {
    selected = keyId;
    refresh();
  }

  // ── Screen: the remote's own drawing code, from the config the Hub pushes to it ──
  // A new screen: its list opens on its selection and home on its first page
  function showScreen() {
    listTop = null;
    homeSelect = 0;
    drawScreen();
  }

  // then(renderer) runs straight after the render, while the module still holds the screen
  let loadedPreview = null;
  async function drawScreen(then) {
    const renderer = await loadRemoteRenderer();
    if (!renderer) return;
    loadedPreview = renderer.preview;
    const { preview, module } = renderer;
    const pushed = devices.slice(0, 16); // the push sends the first 16
    preview.writeRemoteConfig(module, { activities: activities(), devices: pushed, remoteMap: map });

    const running = String(store.get('activities.currentId') || '-1');
    const state = { view: 'activities', select: homeSelect, active: running === '-1' ? '' : preview.remoteActivityId(running) };
    if (screenView === 'devices' || (!screenView && ctxKind() === 'd')) {
      const idx = pushed.findIndex(d => String(d.id) === ctxId());
      if (!screenView && idx >= 0) { state.view = 'device'; state.select = idx; } else state.view = 'devices';
    } else if (!screenView && ctxId() !== '-1') {
      state.view = 'commands';
      state.active = preview.remoteActivityId(ctxId());
    }
    const now = new Date();
    const out = preview.render(module, screenCanvas, {
      ...state, listTop: listTop ?? undefined, theme: renderer.theme, layout: layoutSelect.value,
      battery: 100, minutes: now.getHours() * 60 + now.getMinutes(),
    });
    shown = { view: state.view, ...out };
    if (then) then(renderer);
  }

  async function load(newSlot) {
    slot = newSlot;
    let mapError = null;
    const [m, devs] = await Promise.all([
      api.getRFMapping(slot).catch((e) => { mapError = e?.message || String(e); return null; }),
      api.request('/api/devices').catch(() => null),
    ]);
    // The Hub's push and its device-browser matching read devices.json (/api/devices)
    devices = (devs?.devices || []).filter(d => !isMatter(d));
    // Only a reply from the Hub starts an empty map ({"ok":true,"mappings":[]} = no map yet);
    // after a failed read the editor shows nothing and must not save over the Hub's map
    if (!mapError && !(m && typeof m === 'object' && !Array.isArray(m))) mapError = t('unexpected_reply', 'unexpected reply');
    loadError = mapError;
    saveBtn.disabled = Boolean(loadError);
    if (loadError) toast.error(t('keymap_load_failed_slot', 'Cannot load the key map of slot {slot}: {error}. Saving is off until it loads.', { slot, error: loadError }));
    map = !loadError ? m : {};
    delete map.ok; delete map.mappings; // the Hub's reply when it has no map yet
    map.activities = map.activities || {};
    map.devices = map.devices || {};
    dirty = false;
    numpadDevCtx = ''; // a map loaded again (Revert, Copy from Slot) works the default out again
    ctxSelect.replaceChildren(...ctxOptions());
    const running = String(store.get('activities.currentId') || '-1');
    const wanted = ctx !== 'a:-1' || running === '-1' ? ctx : `a:${running}`;
    ctx = [...ctxSelect.querySelectorAll('option')].some(o => o.value === wanted) ? wanted : 'a:-1';
    ctxSelect.value = ctx;
    refresh();
    showScreen();
    loadTheme();
  }

  const element = h('div', { className: 'card' }, [
    h('div', { className: 'card-header' }, [
      title,
      h('div', { style: { display: 'flex', gap: '8px', alignItems: 'center', flexWrap: 'wrap' } }, [dirtyBadge, copyFrom, copyBtn, revertBtn, clearBtn, saveBtn]),
    ]),
    h('label', { className: 'eb-field eb-ctx' }, [h('span', { text: t('bindings_for', 'Bindings for') }), ctxSelect]),
    h('div', { className: 'eb-layout' }, [
      h('div', { className: 'eb-picture-col' }, [
        pictureWrap,
        kbWrap,
        numpadWrap,
        h('div', { className: 'eb-legend' }, [
          h('span', {}, [h('span', { className: 'eb-swatch eb-here' }), t('legend_set_here', 'Set here')]),
          h('span', {}, [h('span', { className: 'eb-swatch eb-default' }), t('source_inherited', 'Inherited')]),
          h('span', {}, [h('span', { className: 'eb-swatch eb-none' }), t('source_unbound', 'Unbound')]),
        ]),
        h('label', { className: 'eb-field eb-theme' }, [h('span', { text: t('remote_theme', 'Remote theme') }), themeSelect]),
        h('label', { className: 'eb-field eb-theme' }, [h('span', { text: t('home_layout', 'Home layout') }), layoutSelect]),
        h('label', { className: 'eb-field eb-theme' }, [h('span', { text: t('physical_button_navigation', 'Physical button navigation') }), physicalNavSelect]),
      ]),
      h('div', { className: 'eb-panel-col' }, [keyPanel]),
    ]),
  ]);

  // Redraw when the Hub's activities change; views aren't unmounted, so each listener
  // removes itself once the page has gone
  ['activities.list', 'activities.currentId'].forEach((path) => {
    const off = store.on(path, () => {
      if (!element.isConnected) { off(); return; }
      if (path === 'activities.list') {
        ctxSelect.replaceChildren(...ctxOptions());
        ctxSelect.value = ctx;
      }
      refresh();
      drawScreen();
    });
  });

  // Called with the slot's RF status: a remote without a screen gets no device bindings, and a
  // device context in use goes back to the activity defaults
  function setScreenless(value) {
    if (Boolean(value) === screenless) return;
    screenless = Boolean(value);
    ctxSelect.replaceChildren(...ctxOptions());
    if (![...ctxSelect.querySelectorAll('option')].some(o => o.value === ctx)) {
      ctx = 'a:-1';
      screenView = null;
    }
    ctxSelect.value = ctx;
    refresh();
    showScreen();
  }

  function setModel(model) {
    const next = model || 'unknown';
    if (next === remoteModel) return;
    remoteModel = next;
    element.querySelectorAll('.eb-theme').forEach((el) => {
      el.style.display = remoteModel === 'smart_keyboard' ? 'none' : '';
    });
    refresh();
  }

  return { element, load, setScreenless, setModel };
}
