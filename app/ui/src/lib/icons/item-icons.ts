import amazonLogo from '@phosphor-icons/core/assets/regular/amazon-logo.svg?raw';
import appleLogo from '@phosphor-icons/core/assets/regular/apple-logo.svg?raw';
import broadcast from '@phosphor-icons/core/assets/regular/broadcast.svg?raw';
import desktop from '@phosphor-icons/core/assets/regular/desktop.svg?raw';
import devices from '@phosphor-icons/core/assets/regular/devices.svg?raw';
import disc from '@phosphor-icons/core/assets/regular/disc.svg?raw';
import fan from '@phosphor-icons/core/assets/regular/fan.svg?raw';
import filmSlate from '@phosphor-icons/core/assets/regular/film-slate.svg?raw';
import filmStrip from '@phosphor-icons/core/assets/regular/film-strip.svg?raw';
import fire from '@phosphor-icons/core/assets/regular/fire.svg?raw';
import gameController from '@phosphor-icons/core/assets/regular/game-controller.svg?raw';
import garage from '@phosphor-icons/core/assets/regular/garage.svg?raw';
import lightbulb from '@phosphor-icons/core/assets/regular/lightbulb.svg?raw';
import magicWand from '@phosphor-icons/core/assets/regular/magic-wand.svg?raw';
import monitorPlay from '@phosphor-icons/core/assets/regular/monitor-play.svg?raw';
import moonStars from '@phosphor-icons/core/assets/regular/moon-stars.svg?raw';
import musicNotes from '@phosphor-icons/core/assets/regular/music-notes.svg?raw';
import power from '@phosphor-icons/core/assets/regular/power.svg?raw';
import projectorScreen from '@phosphor-icons/core/assets/regular/projector-screen.svg?raw';
import speakerHifi from '@phosphor-icons/core/assets/regular/speaker-hifi.svg?raw';
import speakerSimpleHigh from '@phosphor-icons/core/assets/regular/speaker-simple-high.svg?raw';
import sunHorizon from '@phosphor-icons/core/assets/regular/sun-horizon.svg?raw';
import televisionSimple from '@phosphor-icons/core/assets/regular/television-simple.svg?raw';
import television from '@phosphor-icons/core/assets/regular/television.svg?raw';
import thermometer from '@phosphor-icons/core/assets/regular/thermometer-simple.svg?raw';
import vinylRecord from '@phosphor-icons/core/assets/regular/vinyl-record.svg?raw';
import type { Device } from '../services/types';
import { phosphorPaths } from './phosphor';

/**
 * The icon keywords of activities and devices, as the Hub sends them to the remotes
 * (payload/source/rf_proto.h, `rf_activity_icon_keyword`).
 */
export type IconKeyword =
  | 'watchtv'
  | 'movie'
  | 'music'
  | 'game'
  | 'ps'
  | 'xbox'
  | 'switch'
  | 'shield'
  | 'apple'
  | 'roku'
  | 'firetv'
  | 'pc'
  | 'smarttv'
  | 'sonos'
  | 'receiver'
  | 'light'
  | 'power'
  | 'projector'
  | 'bluray'
  | 'satellite'
  | 'soundbar'
  | 'hifi'
  | 'netflix'
  | 'night'
  | 'fireplace'
  | 'sunrise'
  | 'fan';

const has =
  (...parts: string[]) =>
  (text: string) =>
    parts.some((part) => text.includes(part));
/** Each word with no letter right before or after it: "ps" in "PS5", not in "Apps". */
const word = (...words: string[]) => {
  const patterns = words.map((w) => new RegExp(`(^|[^a-z])${w}($|[^a-z])`));
  return (text: string) => patterns.some((pattern) => pattern.test(text));
};
const either =
  (...tests: ((text: string) => boolean)[]) =>
  (text: string) =>
    tests.some((test) => test(text));

/**
 * The remote's rules, in its order (`rf_activity_icon_match`): audio equipment before music,
 * music before brands, brands and equipment before generic words, so the app shows the icon the
 * remote draws for the same text.
 */
const RULES: readonly (readonly [IconKeyword, (text: string) => boolean])[] = [
  ['soundbar', has('soundbar', 'sound bar')],
  ['hifi', has('hifi', 'hi-fi', 'vinyl', 'turntable', 'record player')],
  ['music', has('music', 'audio', 'radio', 'spotify')],
  ['netflix', has('netflix')],
  ['apple', has('apple')],
  ['roku', has('roku')],
  ['fireplace', has('fireplace')],
  ['firetv', either(has('firetv', 'amazon'), word('fire'))],
  ['shield', has('shield')],
  ['xbox', has('xbox')],
  ['smarttv', has('smarttv', 'smart tv')],
  ['projector', has('projector', 'beamer')],
  ['satellite', either(has('satellite', 'freesat'), word('sat', 'dvb'))],
  ['watchtv', either(has('watchtv', 'television'), word('tv'))],
  ['movie', has('movie', 'cinema', 'stream', 'plex')],
  ['bluray', either(has('dvd', 'blu'), word('disc'))],
  ['game', has('game', 'console')],
  ['ps', either(has('playstation'), word('ps'))],
  // "switch" as the first word ("Switch OLED"), not after another ("HDMI Switch"), as
  // `rf_names_switch_console` reads it.
  ['switch', either(has('nintendo'), (text) => /^switch($|[^a-z])/.test(text))],
  ['pc', either(has('computer', 'laptop'), word('pc'))],
  ['sonos', has('sonos')],
  ['receiver', either(has('receiver', 'heos', 'denon'), word('avr', 'amp'))],
  ['light', has('light', 'lamp', 'bulb')],
  ['power', either(has('power'), word('off'))],
  ['night', has('night', 'sleep', 'bedtime', 'moon')],
  ['sunrise', either(has('sunrise', 'morning'), word('wake'))],
  ['fan', word('fan')],
];

/**
 * The keyword for a stored icon, a name or a Logitech type; null when no rule matches. A stored
 * icon may be a file name (`tv.png`, `.../watchtv_small.png`): its base name counts.
 */
export function iconKeyword(text: string): IconKeyword | null {
  const base = text
    .split('/')
    .pop()!
    .replace(/\.[^.]*$/, '')
    .replace(/_small$/, '')
    .toLowerCase();
  if (!base) return null;
  return RULES.find(([, test]) => test(base))?.[0] ?? null;
}

const icon = (svg: string) => phosphorPaths(svg);
const gamePaths = icon(gameController);
const streamPaths = icon(monitorPlay);
const speakerPaths = icon(speakerHifi);

/**
 * Each keyword's Phosphor icon, the one of the remote's Phosphor sets
 * (tools/remote_render/icon_sets.json, `generic.phosphor`). Brands Phosphor has no logo for
 * take the icon of what they are: a console, a streaming box, a speaker.
 */
const KEYWORD_PATHS: Readonly<Record<IconKeyword, readonly string[]>> = {
  watchtv: icon(television),
  movie: icon(filmSlate),
  music: icon(musicNotes),
  game: gamePaths,
  ps: gamePaths,
  xbox: gamePaths,
  switch: gamePaths,
  shield: streamPaths,
  apple: icon(appleLogo),
  roku: streamPaths,
  firetv: icon(amazonLogo),
  pc: icon(desktop),
  smarttv: icon(televisionSimple),
  sonos: speakerPaths,
  receiver: speakerPaths,
  light: icon(lightbulb),
  power: icon(power),
  projector: icon(projectorScreen),
  bluray: icon(disc),
  satellite: icon(broadcast),
  soundbar: icon(speakerSimpleHigh),
  hifi: icon(vinylRecord),
  netflix: icon(filmStrip),
  night: icon(moonStars),
  fireplace: icon(fire),
  sunrise: icon(sunHorizon),
  fan: icon(fan),
};

const devicePaths = icon(devices);

/**
 * The icon of a Home Assistant device's `group` (docs/API.md 12.3). Its name is Home Assistant's,
 * not written for the AV rules: "Gate Switch" is a relay. Not keywords: the remotes draw no
 * Home Assistant device yet (payload/source/rf_config_push.c), and need this rule once they do.
 */
const HA_GROUP_PATHS: Readonly<Record<string, readonly string[]>> = {
  light: KEYWORD_PATHS.light,
  switch: KEYWORD_PATHS.power,
  fan: KEYWORD_PATHS.fan,
  media_player: speakerPaths,
  cover: icon(garage),
  scene: icon(magicWand),
  climate: icon(thermometer),
};

/**
 * A device's icon, found as the remote finds it (payload/source/remote/remote_config.c,
 * `resolve_device_icon`): from its stored icon, or from its name when it has none. A Home
 * Assistant device without a stored icon takes its group's first.
 */
export function deviceIconPaths(
  device: Pick<Device, 'icon' | 'name'> & Partial<Pick<Device, 'type' | 'group'>>,
): readonly string[] {
  const { icon, name, type, group } = device;
  if (!icon && type === 'HomeAssistant' && group && Object.hasOwn(HA_GROUP_PATHS, group)) {
    return HA_GROUP_PATHS[group];
  }
  const keyword = iconKeyword(icon || name);
  return keyword ? KEYWORD_PATHS[keyword] : devicePaths;
}

/** Every keyword, in the remote's order (`rf_activity_icon_keyword`): the legacy picker's order. */
export const ICON_KEYWORDS = Object.keys(KEYWORD_PATHS) as readonly IconKeyword[];

/** The Logitech stock images older web UIs stored as an activity's icon (`rf_activity_icon_type`). */
const STOCK_IMAGES: Readonly<Record<string, IconKeyword>> = {
  '3bf99e7b-9904-4afa-8d3d-7337cd8e9bfd': 'watchtv',
  'bab09c4a-e61d-4284-b1f3-84135f562217': 'movie',
  '72d0aab4-2ed8-4644-84d2-0031bdae356e': 'music',
  'dec07396-b858-47e8-ae50-4ab346af1d98': 'ps',
  '9d24eb35-468b-4148-a6a2-bb764aa9609c': 'switch',
  '0f40f257-68c8-4f24-9561-3cb3441da395': 'apple',
  '6ebd03b8-c815-48be-adbb-d36e06caac5e': 'roku',
  '5f5e0c9d-1d5a-4f6f-9dd4-243afccd8285': 'firetv',
  '468668ab-2587-4662-9e89-cf66bd70f314': 'pc',
};

/**
 * The keyword of a stock image GUID, with or without `_small`/`_smallon` or extension, matching
 * `rf_activity_icon_from_icon` in `payload/source/rf_proto.h`. An inherited name such as
 * `constructor` is not one.
 */
function stockImage(icon: string): IconKeyword | undefined {
  const guid = icon.split('/').pop()!.toLowerCase().slice(0, 36);
  return Object.hasOwn(STOCK_IMAGES, guid) ? STOCK_IMAGES[guid] : undefined;
}

/**
 * An activity's icon, found as the Hub finds it for the remotes (payload/source/rf_proto.h,
 * `rf_activity_icon_type`): from its stored icon, else its name, else its type, else a TV.
 */
export function activityIconPaths(activity: {
  icon?: string;
  name: string;
  type?: string;
}): readonly string[] {
  const icon = activity.icon ?? '';
  const keyword =
    stockImage(icon) ??
    iconKeyword(icon) ??
    iconKeyword(activity.name) ??
    iconKeyword(activity.type ?? '') ??
    'watchtv';
  return KEYWORD_PATHS[keyword];
}
