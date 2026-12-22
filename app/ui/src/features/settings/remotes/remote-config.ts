import type { RfRemoteConfig } from '../../../lib/services/types';

/**
 * A touchscreen remote's settings (docs/API.md 7.4) as the settings page edits them. The Hub
 * stores each setting under a camelCase and a snake_case name and reads the camelCase one first;
 * the app reads either and writes both, so the file stays consistent whichever client wrote it.
 */

/** The remote's languages, in the order of `language_id` (0 to 6). */
export const REMOTE_LANGUAGES = ['en', 'de', 'fr', 'nl', 'es', 'it', 'he'] as const;
export const REMOTE_THEMES = [
  'classic',
  'dark',
  'light',
  'colourful',
  'aurora',
  'dusk',
  'tide',
] as const;
export const HOME_LAYOUTS = ['theme', 'list', 'grid', 'carousel'] as const;
export const FONT_SIZES = ['normal', 'large', 'xlarge'] as const;
/** The screen timeouts the legacy page offered, in seconds; the Hub takes 5 to 600. */
export const SCREEN_TIMEOUTS = [10, 15, 30, 60, 120] as const;
/** The bounds of the key timings, in milliseconds (payload/source/key_disambig.h). */
export const LONG_PRESS_MS = { min: 200, max: 2000 } as const;
export const DOUBLE_PRESS_MS = { min: 150, max: 800 } as const;

export type RemoteLanguage = (typeof REMOTE_LANGUAGES)[number];
export type RemoteTheme = (typeof REMOTE_THEMES)[number];
export type HomeLayout = (typeof HOME_LAYOUTS)[number];
export type FontSize = (typeof FONT_SIZES)[number];
/** 0 always off, 1 on while the remote is awake, 2 during the night window only. */
export type ButtonBacklight = 0 | 1 | 2;
export type TouchSensitivity = 1 | 2 | 3;

export interface RemoteSettings {
  language: RemoteLanguage;
  confirmActivity: boolean;
  numpadEnabled: boolean;
  /** Headless: screen, touch and motion off; the remote only sends keys. */
  noScreen: boolean;
  /** 1 to 5. */
  brightness: number;
  /** Seconds. */
  timeout: number;
  btnBacklight: ButtonBacklight;
  /** Whole hours, 0 to 23. */
  nightStart: number;
  nightEnd: number;
  theme: RemoteTheme | '';
  layout: HomeLayout;
  fontSize: FontSize;
  touchEnabled: boolean;
  capButtonsEnabled: boolean;
  touchSensitivity: TouchSensitivity;
  gyroEnabled: boolean;
  debugLogging: boolean;
  /** Key press and release frames acknowledged, and sent again once when lost. */
  keyAckEnabled: boolean;
  /** How long a key is held for its long press, and the window of a double press. */
  longPressMs: number;
  doublePressMs: number;
}

export type RemoteSettingName = keyof RemoteSettings;

/** What the Hub stores for a remote that has no settings file yet (`hub_rf`, rf_api.c). */
export const DEFAULT_REMOTE_SETTINGS: RemoteSettings = {
  language: 'en',
  confirmActivity: true,
  numpadEnabled: true,
  noScreen: false,
  brightness: 2,
  timeout: 10,
  btnBacklight: 2,
  nightStart: 22,
  nightEnd: 7,
  // No RF theme id means keep the handset's theme until explicitly selected.
  theme: '',
  layout: 'theme',
  fontSize: 'normal',
  touchEnabled: true,
  capButtonsEnabled: true,
  touchSensitivity: 2,
  gyroEnabled: true,
  debugLogging: false,
  keyAckEnabled: false,
  longPressMs: 500,
  doublePressMs: 280,
};

const inRange = (value: number, min: number, max: number) =>
  Number.isInteger(value) && value >= min && value <= max;

/** How each setting is stored: its other names, and how it reads and writes a stored value. */
interface Codec<T> {
  /** The snake_case names, read when the camelCase one is missing. */
  aliases: readonly string[];
  /** Older camelCase names of the same setting, which hold the plain value. */
  older?: readonly string[];
  read(value: unknown): T | undefined;
  /** The value under a snake_case name: 0 or 1, an index. */
  snake(value: T): unknown;
}

const flag = (...aliases: string[]): Codec<boolean> => ({
  aliases,
  read: (value) =>
    typeof value === 'boolean' ? value : value === 0 || value === 1 ? value === 1 : undefined,
  snake: (value) => (value ? 1 : 0),
});

const number = (min: number, max: number, ...aliases: string[]): Codec<number> => ({
  aliases,
  read: (value) => (typeof value === 'number' && inRange(value, min, max) ? value : undefined),
  snake: (value) => value,
});

/** A word, also stored as its index (`language_id`, `font_size`). */
const word = <T extends string>(words: readonly T[], ...aliases: string[]): Codec<T> => ({
  aliases,
  read: (value) =>
    typeof value === 'number' ? words[value] : words.find((candidate) => candidate === value),
  snake: (value) => words.indexOf(value),
});

const CODECS: { [K in RemoteSettingName]: Codec<RemoteSettings[K]> } = {
  language: word(REMOTE_LANGUAGES, 'language_id'),
  confirmActivity: flag('confirm_act'),
  numpadEnabled: flag(),
  noScreen: flag('no_screen'),
  brightness: number(1, 5),
  timeout: number(5, 600),
  btnBacklight: number(0, 2, 'btn_backlight') as Codec<ButtonBacklight>,
  nightStart: number(0, 23, 'night_start'),
  nightEnd: number(0, 23, 'night_end'),
  theme: word(REMOTE_THEMES),
  layout: word(HOME_LAYOUTS),
  fontSize: word(FONT_SIZES, 'font_size'),
  touchEnabled: flag('touch'),
  capButtonsEnabled: flag('cap_buttons'),
  touchSensitivity: number(1, 3, 'touch_sensitivity') as Codec<TouchSensitivity>,
  gyroEnabled: flag('gyro'),
  debugLogging: { ...flag('debug_logging', 'power_debug'), older: ['powerDebug'] },
  keyAckEnabled: flag('key_ack_enabled'),
  longPressMs: number(LONG_PRESS_MS.min, LONG_PRESS_MS.max),
  doublePressMs: number(DOUBLE_PRESS_MS.min, DOUBLE_PRESS_MS.max),
};

const SETTING_NAMES = Object.keys(CODECS) as RemoteSettingName[];

function readSetting<K extends RemoteSettingName>(
  config: RfRemoteConfig,
  name: K,
): RemoteSettings[K] {
  const codec = CODECS[name];
  for (const key of [name, ...(codec.older ?? []), ...codec.aliases]) {
    const value = codec.read(config[key]);
    if (value !== undefined) return value;
  }
  return DEFAULT_REMOTE_SETTINGS[name];
}

/** The old Physical Button Nav switch under its names, and the Hub's navKeysActive. */
const LEGACY_NAV_FIELDS = [
  'physicalNavEnabled',
  'physical_nav',
  'screen_nav_mode',
  'navKeysActive',
];

/** Whether the slot's map has navigation keys (`navKeysActive`): the home layout is a list. */
export const navKeysActive = (config: RfRemoteConfig): boolean =>
  config['navKeysActive'] === true;

/** The settings in a stored file; a missing or unreadable one takes the Hub's default. */
export function readRemoteSettings(config: RfRemoteConfig): RemoteSettings {
  return Object.fromEntries(
    SETTING_NAMES.map((name) => [name, readSetting(config, name)]),
  ) as unknown as RemoteSettings;
}

/** The settings the user changed. */
export function changedSettings(
  stored: RemoteSettings,
  edited: RemoteSettings,
): RemoteSettingName[] {
  return SETTING_NAMES.filter((name) => stored[name] !== edited[name]);
}

/**
 * The body of `POST /api/rf/remote-config`: the stored file with every setting as the page shows
 * it, under all its names. The Hub replaces the whole file, and a setting the POST leaves out is
 * not the one its GET and its push use for a missing one (touchEnabled and confirmActivity: false
 * against true, rf_api.c and rf_config_push.c): so each goes, and what the page does not edit
 * goes back as it was read.
 */
export function remoteConfigBody(
  config: RfRemoteConfig,
  edited: RemoteSettings,
  slot: number,
): RfRemoteConfig {
  const body: RfRemoteConfig = { ...config, slot };
  // The navigation keys are the button map's now (navKeys): the old switch, which turned on
  // would give every activity the old keys, and the Hub's read-only state stay out.
  for (const key of LEGACY_NAV_FIELDS) delete body[key];
  for (const name of SETTING_NAMES) {
    const codec = CODECS[name] as Codec<unknown>;
    const value = edited[name];
    if (name === 'theme' && value === '') {
      delete body.theme;
      continue;
    }
    for (const key of [name, ...(codec.older ?? [])]) body[key] = value;
    for (const alias of codec.aliases) body[alias] = codec.snake(value);
  }
  return body;
}
