import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import type { RemoteSlotConfig, RfSlot } from '../../../lib/services/types';

/**
 * The pictures of the Harmony remotes whose keys the button map binds (docs/UI_INVENTORY.md
 * 11.3.06 to 11.3.09): each key by the name hub_rf gives it (map_button_code(), and
 * map_smart_keyboard_code() for the Smart Keyboard), its shape in the picture's units and its
 * printed legend. Legends printed on the remote stay as printed; the
 * accessible names are translated ({@link keyName}).
 */
export type Glyph =
  | 'play'
  | 'pause'
  | 'stop'
  | 'rec'
  | 'rew'
  | 'ff'
  | 'up'
  | 'down'
  | 'left'
  | 'right'
  | 'mute'
  | 'back'
  | 'bulb'
  | 'plug'
  | 'tap'
  | 'prev'
  | 'next'
  | 'playpause';

export type KeyColour = 'red' | 'green' | 'yellow' | 'blue';

export interface KeyShape {
  id: string;
  /** x, y, width, height, corner radius. */
  rect?: readonly [number, number, number, number, number];
  poly?: readonly (readonly [number, number])[];
  /** Centre x, y and radius. */
  circle?: readonly [number, number, number];
  text?: string;
  glyph?: Glyph;
  colour?: KeyColour;
  /** Where the legend goes, when not at the shape's centre. */
  at?: readonly [number, number];
  size?: number;
}

export interface RemoteDrawing {
  /** The viewBox: x, y, width, height. */
  view: readonly [number, number, number, number];
  /** The body: x, y, width, height, corner radius. */
  body: readonly [number, number, number, number, number];
  /** Where the touch screen is: x, y, width, height. */
  screen?: readonly [number, number, number, number];
  /** The two capacitive keys under the screen, which stay on the remote: x, y, width, height. */
  screenKeys?: readonly (readonly [number, number, number, number])[];
  keys: readonly KeyShape[];
}

/** The picture the page shows for a slot's remote. */
export type RemoteModel = 'touch' | 'companion' | 'smart_control' | 'smart_keyboard';

const pad = (x: number, y: number, w: number, h: number, r = 12) =>
  ({ rect: [x, y, w, h, r] }) as const;

/**
 * The touchscreen remotes (Elite, Ultimate), traced at 4x from a 160x515 front photo. Ha1..Ha4
 * (KEY_PROG1..4) run top to bottom, then left to right: Ha1, Ha2 the lights on the left, Ha3, Ha4
 * the plugs on the right, as the Companion sends them too.
 */
export const TOUCH_REMOTE: RemoteDrawing = {
  view: [30, 0, 580, 1900],
  body: [40, 10, 560, 1880, 130],
  screen: [118, 192, 398, 532],
  screenKeys: [
    [110, 848, 142, 45],
    [378, 848, 142, 45],
  ],
  keys: [
    { id: 'PowerOffActivity', ...pad(125, 88, 92, 30, 15), text: 'Off', size: 18 },
    { id: 'Rewind', ...pad(97, 950, 145, 50), glyph: 'rew' },
    { id: 'Play', ...pad(276, 948, 80, 66, 10), glyph: 'play' },
    { id: 'FastForward', ...pad(392, 950, 143, 50), glyph: 'ff' },
    { id: 'Record', ...pad(97, 1032, 145, 50), glyph: 'rec' },
    { id: 'Pause', ...pad(276, 1018, 80, 66, 10), glyph: 'pause' },
    { id: 'Stop', ...pad(392, 1032, 143, 50), glyph: 'stop' },
    {
      id: 'Exit',
      poly: [
        [97, 1112],
        [270, 1112],
        [234, 1165],
        [97, 1165],
      ],
      text: 'Exit',
      at: [168, 1139],
    },
    {
      id: 'Menu',
      poly: [
        [535, 1112],
        [362, 1112],
        [398, 1165],
        [535, 1165],
      ],
      text: 'Menu',
      at: [464, 1139],
    },
    {
      id: 'VolumeUp',
      poly: [
        [95, 1195],
        [205, 1195],
        [158, 1298],
        [95, 1298],
      ],
      text: 'Vol +',
      at: [134, 1250],
    },
    {
      id: 'VolumeDown',
      poly: [
        [95, 1306],
        [158, 1306],
        [205, 1410],
        [95, 1410],
      ],
      text: 'Vol −',
      at: [134, 1356],
    },
    {
      id: 'ChannelUp',
      poly: [
        [537, 1195],
        [427, 1195],
        [474, 1298],
        [537, 1298],
      ],
      text: 'Ch +',
      at: [498, 1250],
    },
    {
      id: 'ChannelDown',
      poly: [
        [537, 1306],
        [474, 1306],
        [427, 1410],
        [537, 1410],
      ],
      text: 'Ch −',
      at: [498, 1356],
    },
    {
      id: 'DirectionUp',
      poly: [
        [316, 1300],
        [252, 1232],
        [316, 1165],
        [381, 1232],
      ],
      glyph: 'up',
      at: [316, 1200],
    },
    {
      id: 'DirectionRight',
      poly: [
        [316, 1300],
        [381, 1232],
        [446, 1300],
        [381, 1367],
      ],
      glyph: 'right',
      at: [412, 1300],
    },
    {
      id: 'DirectionDown',
      poly: [
        [316, 1300],
        [381, 1367],
        [316, 1435],
        [252, 1367],
      ],
      glyph: 'down',
      at: [316, 1400],
    },
    {
      id: 'DirectionLeft',
      poly: [
        [316, 1300],
        [252, 1367],
        [188, 1300],
        [252, 1232],
      ],
      glyph: 'left',
      at: [220, 1300],
    },
    { id: 'Select', circle: [316, 1300, 56], text: 'OK', size: 26 },
    {
      id: 'VolumeMute',
      poly: [
        [97, 1438],
        [234, 1438],
        [270, 1490],
        [97, 1490],
      ],
      glyph: 'mute',
      at: [168, 1464],
    },
    {
      id: 'Back',
      poly: [
        [535, 1438],
        [398, 1438],
        [362, 1490],
        [535, 1490],
      ],
      glyph: 'back',
      at: [464, 1464],
    },
    { id: 'Dvr', ...pad(97, 1532, 141, 53, 10), text: 'DVR' },
    { id: 'Guide', ...pad(247, 1532, 140, 53, 10), text: 'Guide' },
    { id: 'Info', ...pad(396, 1532, 139, 53, 10), text: 'Info' },
    { id: 'Red', ...pad(97, 1618, 86, 44), colour: 'red' },
    { id: 'Green', ...pad(215, 1618, 85, 44), colour: 'green' },
    { id: 'Yellow', ...pad(332, 1618, 86, 44), colour: 'yellow' },
    { id: 'Blue', ...pad(450, 1618, 85, 44), colour: 'blue' },
    { id: 'Ha1', ...pad(97, 1690, 145, 52), glyph: 'bulb' },
    { id: 'RockerUp', ...pad(276, 1690, 80, 66, 10), text: '+', size: 30 },
    { id: 'Ha3', ...pad(392, 1690, 143, 52), glyph: 'plug' },
    { id: 'Ha2', ...pad(97, 1772, 145, 52), glyph: 'bulb' },
    { id: 'RockerDown', ...pad(276, 1760, 80, 66, 10), text: '−', size: 30 },
    { id: 'Ha4', ...pad(392, 1772, 143, 52), glyph: 'plug' },
  ],
};

/** Three keys across the Companion's width: wide, narrow, wide. */
const trio = (
  y: number,
  h: number,
  [a, b, c]: readonly [Partial<KeyShape>, Partial<KeyShape>, Partial<KeyShape>],
  ids: readonly [string, string, string],
): KeyShape[] => [
  { id: ids[0], ...pad(50, y, 100, h), ...a },
  { id: ids[1], ...pad(170, y, 60, h, 10), ...b },
  { id: ids[2], ...pad(250, y, 100, h), ...c },
];

const playbackRows = (y: number): KeyShape[] => [
  ...trio(
    y,
    46,
    [{ glyph: 'rew' }, { glyph: 'play' }, { glyph: 'ff' }],
    ['Rewind', 'Play', 'FastForward'],
  ),
  ...trio(
    y + 56,
    46,
    [{ glyph: 'rec' }, { glyph: 'pause' }, { glyph: 'stop' }],
    ['Record', 'Pause', 'Stop'],
  ),
];

const homeRows = (y: number): KeyShape[] => [
  ...trio(
    y,
    46,
    [{ glyph: 'bulb' }, { text: '+', size: 26 }, { glyph: 'plug' }],
    ['Ha1', 'RockerUp', 'Ha3'],
  ),
  ...trio(
    y + 56,
    46,
    [{ glyph: 'bulb' }, { text: '−', size: 26 }, { glyph: 'plug' }],
    ['Ha2', 'RockerDown', 'Ha4'],
  ),
];

/** The rows of the Companion from the colour keys to Mute and Back, which both models share. */
const middleRows = (y: number): KeyShape[] => [
  ...(['red', 'green', 'yellow', 'blue'] as const).map((colour, index) => ({
    id: colour[0]!.toUpperCase() + colour.slice(1),
    ...pad(50 + index * 80, y, 60, 28, 10),
    colour,
  })),
  { id: 'Dvr', ...pad(50, y + 50, 90, 40, 10), text: 'DVR' },
  { id: 'Guide', ...pad(155, y + 50, 90, 40, 10), text: 'Guide' },
  { id: 'Info', ...pad(260, y + 50, 90, 40, 10), text: 'Info' },
  { id: 'Exit', ...pad(50, y + 110, 130, 40), text: 'Exit' },
  { id: 'Menu', ...pad(220, y + 110, 130, 40), text: 'Menu' },
  { id: 'VolumeUp', ...pad(40, y + 170, 64, 100), text: 'Vol +', size: 18 },
  { id: 'VolumeDown', ...pad(40, y + 280, 64, 100), text: 'Vol −', size: 18 },
  { id: 'DirectionUp', ...pad(165, y + 170, 70, 56), glyph: 'up' },
  { id: 'DirectionLeft', ...pad(112, y + 240, 50, 70), glyph: 'left' },
  { id: 'Select', circle: [200, y + 275, 34], text: 'OK', size: 22 },
  { id: 'DirectionRight', ...pad(238, y + 240, 50, 70), glyph: 'right' },
  { id: 'DirectionDown', ...pad(165, y + 324, 70, 56), glyph: 'down' },
  { id: 'ChannelUp', ...pad(296, y + 170, 64, 100), text: 'Ch +', size: 18 },
  { id: 'ChannelDown', ...pad(296, y + 280, 64, 100), text: 'Ch −', size: 18 },
  { id: 'VolumeMute', ...pad(50, y + 400, 130, 40), glyph: 'mute' },
  { id: 'Back', ...pad(220, y + 400, 130, 40), glyph: 'back' },
];

const numberRows = (y: number): KeyShape[] =>
  ['1', '2', '3', '4', '5', '6', '7', '8', '9', '-', '0', 'E'].map((text, index) => ({
    id: text === '-' ? 'NumberPlus' : text === 'E' ? 'NumberEnter' : `Number${text}`,
    ...pad(50 + (index % 3) * 110, y + Math.floor(index / 3) * 54, 80, 44, 10),
    text,
    size: 22,
  }));

/** The remotes without a screen: Off, the three activity keys, then the rows below. */
function screenlessRemote(smartControl: boolean): RemoteDrawing {
  const top: KeyShape[] = [
    { id: 'PowerOffActivity', ...pad(160, 40, 80, 34, 17), text: 'Off', size: 18 },
    { id: 'MusicActivity', ...pad(50, 100, 80, 56), text: 'Music', size: 16 },
    { id: 'WatchTVActivity', ...pad(160, 100, 80, 56), text: 'TV', size: 16 },
    { id: 'MovieActivity', ...pad(270, 100, 80, 56), text: 'Movie', size: 16 },
  ];
  // The Smart Control has playback keys where the Companion has its home control keys, and
  // none below Mute and Back.
  const keys = smartControl
    ? [...top, ...playbackRows(186), ...middleRows(310), ...numberRows(780)]
    : [...top, ...homeRows(186), ...middleRows(310), ...playbackRows(770), ...numberRows(900)];
  const height = (smartControl ? 780 : 900) + 4 * 54 + 30;
  return { view: [0, 0, 400, height], body: [10, 10, 380, height - 20, 90], keys };
}

export const COMPANION = screenlessRemote(false);
export const SMART_CONTROL = screenlessRemote(true);

/**
 * The number pad of the touchscreen remotes: a page of the running activity (a right-to-left
 * swipe on its screen). Its keys are hard keys of the activity, as on the Companion.
 */
export const NUMBER_PAD: RemoteDrawing = {
  view: [40, 0, 320, 216],
  body: [40, 0, 320, 216, 24],
  keys: numberRows(0).map((key) => ({
    ...key,
    rect: [key.rect![0], key.rect![1] + 6, 80, 44, 10],
  })),
};

/**
 * The gesture screen of the touchscreen remotes, pulled up from an activity's screen: a swipe or
 * a tap is the key SwipeUp .. Tap of the activity (docs/UI_INVENTORY.md 11.3.17).
 */
export const GESTURE_PAD: RemoteDrawing = {
  view: [0, 0, 300, 220],
  body: [0, 0, 300, 220, 24],
  keys: [
    { id: 'SwipeUp', ...pad(110, 10, 80, 60), glyph: 'up' },
    { id: 'SwipeLeft', ...pad(20, 80, 80, 60), glyph: 'left' },
    { id: 'Tap', ...pad(110, 80, 80, 60), glyph: 'tap' },
    { id: 'SwipeRight', ...pad(200, 80, 80, 60), glyph: 'right' },
    { id: 'SwipeDown', ...pad(110, 150, 80, 60), glyph: 'down' },
  ],
};

/** Keys side by side across the Smart Keyboard's width, all as wide and 60 high. */
const row = (y: number, keys: readonly Omit<KeyShape, 'rect'>[]): KeyShape[] => {
  const w = (340 - 10 * (keys.length - 1)) / keys.length;
  return keys.map((key, index) => ({ ...key, ...pad(30 + index * (w + 10), y, w, 60, 10) }));
};

/**
 * The Harmony Smart Keyboard's remote keys, in the order of #505's web pages: the activity and
 * navigation keys, the media and volume keys, the transport keys, then the arrows, channel, colour
 * and Off keys. No more than four keys a row, so that each one is 48 px or more on a phone. Its
 * typing keys are {@link KEYBOARD}.
 */
export const SMART_KEYBOARD: RemoteDrawing = {
  view: [0, 0, 400, 910],
  body: [10, 10, 380, 890, 60],
  keys: [
    ...row(30, [
      { id: 'Media', text: 'Media' },
      { id: 'Home', text: 'Home' },
      { id: 'MusicActivity', text: 'Music' },
    ]),
    ...row(100, [
      { id: 'Dvr', text: 'DVR' },
      { id: 'Back', glyph: 'back' },
      { id: 'Search', text: 'Search' },
    ]),
    ...row(170, [
      { id: 'Guide', text: 'Guide' },
      { id: 'Menu', text: 'Menu' },
      { id: 'Info', text: 'Info' },
    ]),
    ...row(240, [
      { id: 'SkipBackward', glyph: 'prev' },
      { id: 'PlayPause', glyph: 'playpause' },
      { id: 'SkipForward', glyph: 'next' },
    ]),
    ...row(310, [
      { id: 'VolumeMute', glyph: 'mute' },
      { id: 'VolumeDown', text: 'Vol −' },
      { id: 'VolumeUp', text: 'Vol +' },
      { id: 'Exit', text: 'Exit' },
    ]),
    ...row(380, [
      { id: 'Record', glyph: 'rec' },
      { id: 'Rewind', glyph: 'rew' },
      { id: 'Play', glyph: 'play' },
    ]),
    ...row(450, [
      { id: 'FastForward', glyph: 'ff' },
      { id: 'Pause', glyph: 'pause' },
      { id: 'Stop', glyph: 'stop' },
    ]),
    { id: 'DirectionUp', ...pad(100, 530, 70, 60), glyph: 'up' },
    { id: 'DirectionLeft', ...pad(30, 600, 64, 60), glyph: 'left' },
    { id: 'Select', ...pad(100, 600, 70, 60), text: 'OK', size: 22 },
    { id: 'DirectionRight', ...pad(176, 600, 64, 60), glyph: 'right' },
    { id: 'DirectionDown', ...pad(100, 670, 70, 60), glyph: 'down' },
    { id: 'ChannelUp', ...pad(260, 530, 110, 95), text: 'Ch +' },
    { id: 'ChannelDown', ...pad(260, 635, 110, 95), text: 'Ch −' },
    ...row(
      750,
      (['red', 'green', 'yellow', 'blue'] as const).map((colour) => ({
        id: colour[0]!.toUpperCase() + colour.slice(1),
        colour,
      })),
    ),
    { id: 'PowerOffActivity', ...pad(30, 820, 340, 60), text: 'Off' },
  ],
};

/** A key of the Smart Keyboard's typing rows: its name, its legend and its width. */
type TypingKey = readonly [id: string, text: string, width?: number];

/** A row of typing keys from the left edge, a word in a smaller legend than a character. */
function typingRow(y: number, keys: readonly TypingKey[]): KeyShape[] {
  let x = 16;
  return keys.map(([id, text, width = 42]) => {
    const key = { id, ...pad(x, y, width, 40, 6), text, size: text.length === 1 ? 26 : 18 };
    x += width + 4;
    return key;
  });
}

const typed = (prefix: string, chars: string): TypingKey[] =>
  [...chars].map((char) => [prefix + char, char]);

/**
 * The typing keys of the Harmony Smart Keyboard, a second picture as the number pad is: each is a
 * key of the slot's map. PgUp and PgDn are UpArrow and DownArrow, and Enter is NumberEnter, the
 * names hub_rf gives them.
 */
export const KEYBOARD: RemoteDrawing = {
  view: [0, 0, 730, 256],
  body: [0, 0, 730, 256, 24],
  keys: [
    ...typingRow(16, [
      ['Escape', 'Esc', 46],
      ...Array.from({ length: 12 }, (_, index): TypingKey => [`F${index + 1}`, `F${index + 1}`]),
      ['Insert', 'Ins', 46],
      ['Delete', 'Del', 46],
    ]),
    ...typingRow(62, [
      ['Grave', '`'],
      ...typed('Number', '1234567890'),
      ['Minus', '-'],
      ['Equal', '='],
      ['UpArrow', 'PgUp', 100],
    ]),
    ...typingRow(108, [
      ['Tab', 'Tab', 64],
      ...typed('Key', 'QWERTYUIOP'),
      ['BracketLeft', '['],
      ['BracketRight', ']'],
      ['Backslash', '\\', 78],
    ]),
    ...typingRow(154, [
      ['CapsLock', 'Caps', 76],
      ...typed('Key', 'ASDFGHJKL'),
      ['Semicolon', ';'],
      ['Apostrophe', "'"],
      ['NumberEnter', 'Enter', 112],
    ]),
    ...typingRow(200, [
      ...typed('Key', 'ZXCVBNM'),
      ['Comma', ','],
      ['Period', '.'],
      ['Slash', '/'],
      ['Space', 'Space', 118],
      ['End', 'End', 56],
      ['DownArrow', 'PgDn', 56],
    ]),
  ],
};

export const DRAWINGS: Record<RemoteModel, RemoteDrawing> = {
  touch: TOUCH_REMOTE,
  companion: COMPANION,
  smart_control: SMART_CONTROL,
  smart_keyboard: SMART_KEYBOARD,
};

/**
 * The remote in a slot, from the RF status: a Companion, Smart Control or Smart Keyboard sends
 * keys only. The Hub reports a Smart Keyboard paired under its "K400" or "Keyboard" slot name as
 * smart_keyboard too (rf_slot_model_id()). An empty slot shows the touch remote, the Hub's
 * default.
 */
export function remoteModel(slot: RfSlot | undefined): RemoteModel {
  if (slot?.model === 'smart_control' || slot?.model === 'smart_keyboard') return slot.model;
  const screenless =
    slot?.has_screen === false || ['companion', 'usb_dongle'].includes(slot?.model ?? '');
  return screenless ? 'companion' : 'touch';
}

/** Whether a touch remote is set to headless: then it has no screen to show anything on. */
export const isHeadless = (config: RemoteSlotConfig) =>
  Boolean(config.no_screen || config.noScreen);

/**
 * The keys the remote's physical navigation takes over (Select, Back, Up, Down, Tab on the screen)
 * when its settings turn it on: they cannot be bound then (rf_keymap.c).
 */
export const PHYSICAL_NAV_KEYS: ReadonlySet<string> = new Set([
  'Ha1',
  'Ha2',
  'Ha3',
  'Ha4',
  'RockerUp',
  'RockerDown',
]);

export const physicalNavOn = (config: RemoteSlotConfig): boolean =>
  Boolean(
    config['physicalNavEnabled'] || config['physical_nav'] === 1 || config['physical_nav'] === true,
  );

const NAMES: Record<string, MessageKey> = {
  PowerOffActivity: 'remote_keys.off',
  MusicActivity: 'remote_keys.music',
  WatchTVActivity: 'remote_keys.watch_tv',
  MovieActivity: 'remote_keys.movie',
  Rewind: 'remote_keys.rewind',
  Play: 'remote_keys.play',
  FastForward: 'remote_keys.fast_forward',
  Record: 'remote_keys.record',
  Pause: 'remote_keys.pause',
  Stop: 'remote_keys.stop',
  Exit: 'remote_keys.exit',
  Menu: 'remote_keys.menu',
  VolumeUp: 'remote_keys.volume_up',
  VolumeDown: 'remote_keys.volume_down',
  ChannelUp: 'remote_keys.channel_up',
  ChannelDown: 'remote_keys.channel_down',
  DirectionUp: 'remote_keys.up',
  DirectionDown: 'remote_keys.down',
  DirectionLeft: 'remote_keys.left',
  DirectionRight: 'remote_keys.right',
  Select: 'remote_keys.ok',
  VolumeMute: 'remote_keys.mute',
  Back: 'remote_keys.back',
  Dvr: 'remote_keys.dvr',
  Guide: 'remote_keys.guide',
  Info: 'remote_keys.info',
  Red: 'remote_keys.red',
  Green: 'remote_keys.green',
  Yellow: 'remote_keys.yellow',
  Blue: 'remote_keys.blue',
  Ha1: 'remote_keys.light_1',
  Ha2: 'remote_keys.light_2',
  Ha3: 'remote_keys.plug_1',
  Ha4: 'remote_keys.plug_2',
  RockerUp: 'remote_keys.dimmer_up',
  RockerDown: 'remote_keys.dimmer_down',
  NumberPlus: 'remote_keys.dash',
  NumberEnter: 'remote_keys.enter',
  SwipeUp: 'remote_keys.swipe_up',
  SwipeDown: 'remote_keys.swipe_down',
  SwipeLeft: 'remote_keys.swipe_left',
  SwipeRight: 'remote_keys.swipe_right',
  Tap: 'remote_keys.tap',
  Media: 'remote_keys.media',
  Home: 'remote_keys.home',
  Search: 'remote_keys.search',
  SkipBackward: 'remote_keys.previous',
  PlayPause: 'remote_keys.play_pause',
  SkipForward: 'remote_keys.next',
  Escape: 'remote_keys.escape',
  Insert: 'remote_keys.insert',
  Delete: 'remote_keys.delete',
  End: 'remote_keys.end',
  UpArrow: 'remote_keys.page_up',
  DownArrow: 'remote_keys.page_down',
  Tab: 'remote_keys.tab',
  CapsLock: 'remote_keys.caps_lock',
  Space: 'remote_keys.space',
  Grave: 'remote_keys.grave',
  Minus: 'remote_keys.minus',
  Equal: 'remote_keys.equal',
  BracketLeft: 'remote_keys.bracket_left',
  BracketRight: 'remote_keys.bracket_right',
  Backslash: 'remote_keys.backslash',
  Semicolon: 'remote_keys.semicolon',
  Apostrophe: 'remote_keys.apostrophe',
  Comma: 'remote_keys.comma',
  Period: 'remote_keys.period',
  Slash: 'remote_keys.slash',
};

/** The keys named with a digit, a letter or a number (Number7, KeyQ, F11), and the message's parameter. */
const NUMBERED: readonly (readonly [RegExp, MessageKey, string])[] = [
  [/^Number(\d)$/, 'remote_keys.number', 'digit'],
  [/^Key([A-Z])$/, 'remote_keys.letter', 'letter'],
  [/^F(\d{1,2})$/, 'remote_keys.function_key', 'number'],
];

/** A key's name in the user's language; a key this app does not know keeps the Hub's name. */
export function keyName(id: string): string {
  for (const [pattern, message, parameter] of NUMBERED) {
    const value = pattern.exec(id)?.[1];
    if (value !== undefined) return t(message, { [parameter]: value });
  }
  const name = NAMES[id];
  return name ? t(name) : id;
}
