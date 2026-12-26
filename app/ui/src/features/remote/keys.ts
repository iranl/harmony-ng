import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import { commandOf } from '../../lib/services/devices';
import type { Activity, Device, DeviceCommand } from '../../lib/services/types';
import { activityDeviceIds } from '../activities/sequence';
import { changeRepeats, haValueSpec, nameWithStep } from '../devices/ha-value';

/** What a key sends: one command of one device. */
export interface KeyBinding {
  readonly device: Device;
  readonly command: DeviceCommand;
  /** The fixed value a saved button sends with a Home Assistant command (docs/API.md 12.4). */
  readonly value?: number | string;
  /** Instead of `value`: how much the button changes a slider by (12.4). */
  readonly by?: number;
  /**
   * The caption of a key saved in a layout, in place of its role's (docs/UI_DESIGN.md 7.3): the
   * one the admin gave it, or its command's name when it sends none of the role's commands.
   */
  readonly label?: string;
}

/** The colours a key can have, drawn with the `--key-*` tokens. */
export const KEY_COLOURS = ['red', 'green', 'yellow', 'blue'] as const;
export type KeyColour = (typeof KEY_COLOURS)[number];

/** A key of the remote: its caption (also its name), what it sends and how a hold acts. */
export interface RemoteKey {
  /** Which of the app's keys it is; a button of the user's is none. */
  readonly role?: KeyRole;
  readonly label: string;
  /** Null when no device of the remote has the command: the key shows, inactive. */
  readonly binding: KeyBinding | null;
  /** A held key repeats (press, hold, release); otherwise it fires once, when it is let go. */
  readonly repeats: boolean;
  /** Its label is the user's or its command's: it shows in place of the role's icon. */
  readonly captioned?: boolean;
  /** The colour the admin gave a saved button: decoration only, it never says a state. */
  readonly tint?: KeyColour;
}

/** Which devices a key looks at first: the one that shows the picture, plays sound or navigates. */
export type DeviceRank = 'nav' | 'audio' | 'display';

interface RoleSpec {
  readonly rank: DeviceRank;
  /** Command names, folded as {@link commandKeyName} folds them, best first. */
  readonly names: readonly string[];
}

/**
 * The keys a remote is made of, with the commands each looks for, in the order the legacy remote
 * engine fills its default layout (android-app/src/remote/engine_base.js `generateDefaultLayout`):
 * a command is given to the first key that finds it, so `Exit` is Back's only on a device without
 * `Back`, and a lone `PlayPause` is Play's.
 */
const ROLES = {
  power: {
    rank: 'display',
    names: ['powertoggle', 'power', 'poweron', 'pwr', 'standby', 'standbytoggle', 'systempower'],
  },
  input: {
    rank: 'display',
    names: ['inputnext', 'input', 'source', 'inputsource', 'inputhdmi1', 'hdmi'],
  },
  home: { rank: 'nav', names: ['home', 'smart', 'hub', 'mainmenu', 'topmenu', 'rootmenu'] },
  guide: { rank: 'display', names: ['guide', 'epg', 'programguide', 'livetv', 'tvguide'] },
  info: {
    rank: 'display',
    names: ['info', 'display', 'status', 'osd', 'displayinfo', 'information'],
  },
  menu: {
    rank: 'nav',
    names: ['menu', 'settings', 'setup', 'options', 'tools', 'actionmenu', 'preferences'],
  },
  back: {
    rank: 'nav',
    names: ['back', 'return', 'exit', 'escape', 'esc', 'goback', 'backspace'],
  },
  up: {
    rank: 'nav',
    names: ['directionup', 'cursorup', 'arrowup', 'navup', 'up', 'uparrow'],
  },
  exit: { rank: 'nav', names: ['exit', 'clear', 'cancel', 'close'] },
  volumeUp: { rank: 'audio', names: ['volumeup', 'volup', 'volumeplus', 'volplus'] },
  left: {
    rank: 'nav',
    names: ['directionleft', 'cursorleft', 'arrowleft', 'navleft', 'left', 'leftarrow'],
  },
  select: {
    rank: 'nav',
    names: ['select', 'ok', 'enter', 'confirm', 'center', 'selectenter', 'cursorenter'],
  },
  right: {
    rank: 'nav',
    names: ['directionright', 'cursorright', 'arrowright', 'navright', 'right', 'rightarrow'],
  },
  channelUp: {
    rank: 'display',
    names: ['channelup', 'chup', 'channelplus', 'chplus', 'pageup', 'pgup', 'nextchannel'],
  },
  volumeDown: { rank: 'audio', names: ['volumedown', 'voldown', 'volumeminus', 'volminus'] },
  replay: {
    rank: 'nav',
    names: ['replay', 'jumpback', 'instantreplay', 'quickskip', 'skipback'],
  },
  down: {
    rank: 'nav',
    names: ['directiondown', 'cursordown', 'arrowdown', 'navdown', 'down', 'downarrow'],
  },
  skip: { rank: 'nav', names: ['skipforward', 'nexttrack', 'jumpforward', 'advance', 'skip'] },
  channelDown: {
    rank: 'display',
    names: [
      'channeldown',
      'chdown',
      'channelminus',
      'chminus',
      'pagedown',
      'pgdown',
      'previouschannel',
      'prevchannel',
    ],
  },
  mute: { rank: 'audio', names: ['mute', 'volumemute', 'mutetoggle', 'soundmute'] },
  audio: {
    rank: 'audio',
    names: ['audio', 'soundtrack', 'audiotrack', 'sound', 'surround', 'soundmode'],
  },
  options: { rank: 'nav', names: ['popupmenu', 'popup', 'options', 'tools', 'quickmenu'] },
  subtitles: { rank: 'nav', names: ['subtitle', 'subtitles', 'cc', 'closedcaption'] },
  previousChannel: {
    rank: 'display',
    names: ['prevchannel', 'previouschannel', 'lastchannel', 'last', 'prev', 'recall', 'jump'],
  },
  rewind: {
    rank: 'nav',
    names: ['rewind', 'rev', 'scanrev', 'skipback', 'previoustrack', 'skipbackward'],
  },
  play: { rank: 'nav', names: ['play', 'playpause'] },
  pause: { rank: 'nav', names: ['pause', 'playpause'] },
  stop: { rank: 'nav', names: ['stop'] },
  fastForward: {
    rank: 'nav',
    names: ['fastforward', 'ff', 'forward', 'ffwd', 'scanfwd', 'skipforward', 'nexttrack'],
  },
  pageUp: { rank: 'nav', names: ['pageup', 'pgup'] },
  pageDown: { rank: 'nav', names: ['pagedown', 'pgdown'] },
  record: { rank: 'nav', names: ['record', 'rec'] },
  dvr: { rank: 'nav', names: ['dvr', 'list', 'recordedtv', 'recordings'] },
  red: { rank: 'display', names: ['red', 'colorred', 'buttonred'] },
  green: { rank: 'display', names: ['green', 'colorgreen', 'buttongreen'] },
  yellow: { rank: 'display', names: ['yellow', 'coloryellow', 'buttonyellow'] },
  blue: { rank: 'display', names: ['blue', 'colorblue', 'buttonblue'] },
} as const satisfies Record<string, RoleSpec>;

export type KeyRole = keyof typeof ROLES;

/** What a remote's keys send, by role; a role no device has a command for is left out. */
export type KeyBindings = Partial<Record<KeyRole, KeyBinding>>;

const LABELS: Readonly<Record<KeyRole, MessageKey>> = {
  power: 'remote.key_power',
  input: 'remote.key_input',
  home: 'remote.key_home',
  guide: 'remote.key_guide',
  info: 'remote.key_info',
  menu: 'remote.key_menu',
  back: 'remote.key_back',
  up: 'remote.key_up',
  exit: 'remote.key_exit',
  volumeUp: 'remote.key_volume_up',
  left: 'remote.key_left',
  select: 'remote.key_select',
  right: 'remote.key_right',
  channelUp: 'remote.key_channel_up',
  volumeDown: 'remote.key_volume_down',
  replay: 'remote.key_replay',
  down: 'remote.key_down',
  skip: 'remote.key_skip',
  channelDown: 'remote.key_channel_down',
  mute: 'remote.key_mute',
  audio: 'remote.key_audio',
  options: 'remote.key_options',
  subtitles: 'remote.key_subtitles',
  previousChannel: 'remote.key_previous_channel',
  rewind: 'remote.key_rewind',
  play: 'remote.key_play',
  pause: 'remote.key_pause',
  stop: 'remote.key_stop',
  fastForward: 'remote.key_fast_forward',
  pageUp: 'remote.key_page_up',
  pageDown: 'remote.key_page_down',
  record: 'remote.key_record',
  dvr: 'remote.key_dvr',
  red: 'remote.key_red',
  green: 'remote.key_green',
  yellow: 'remote.key_yellow',
  blue: 'remote.key_blue',
};

export const isKeyRole = (value: unknown): value is KeyRole =>
  typeof value === 'string' && Object.hasOwn(LABELS, value);

/** The name of a role's key: `Menu`. */
export const roleLabel = (role: KeyRole): string => t(LABELS[role]);

/**
 * The key of a role, with the command the remote's devices give it, if any, named as its binding
 * says when a saved layout gave it a caption of its own.
 */
export function roleKey(role: KeyRole, bindings: KeyBindings): RemoteKey {
  const binding = bindings[role] ?? null;
  return {
    role,
    label: binding?.label ?? roleLabel(role),
    captioned: binding?.label !== undefined,
    binding,
    repeats: binding !== null && bindingRepeats(binding),
  };
}

/** "OK → Shield · Select": what a key sends, for the status line and the hover preview. */
export function keyTarget({ label, binding }: RemoteKey): string {
  if (!binding) return t('remote.key_unbound', { key: label });
  const { device, command, by } = binding;
  return t('remote.key_target', {
    key: label,
    device: device.name,
    command: nameWithStep(command.name, haValueSpec(device, command, [device]), by),
  });
}

/** Whether `name` is one of the commands the key of `role` looks for, matched as the legacy remote does. */
export function isRoleCommand(role: KeyRole, name: string): boolean {
  return (ROLES[role].names as readonly string[]).includes(commandKeyName(name));
}

/**
 * The legacy remote's command name match: case and punctuation ignored, `+` read as up and `-` as
 * down, so `Volume+`, `volume_up` and `VolumeUp` are one key.
 */
export function commandKeyName(name: string): string {
  return name
    .toLowerCase()
    .replace(/\+/g, 'up')
    .replace(/-/g, 'down')
    .replace(/[^a-z0-9]/g, '');
}

/** A device's command of that name, as {@link commandKeyName} matches names. */
export function commandNamed(device: Device, name: string): DeviceCommand | undefined {
  const key = commandKeyName(name);
  return device.commands.map(commandOf).find((command) => commandKeyName(command.name) === key);
}

/**
 * The devices an activity's remote sends to: the activity's own, then those its sequences name.
 * An activity that names none (an older file) gets every device, as in the legacy remote.
 */
export function activityDevices(activity: Activity, devices: readonly Device[]): Device[] {
  const ids = new Set(activityDeviceIds(activity));
  return ids.size === 0 ? [...devices] : devices.filter((device) => ids.has(device.id));
}

// Guesses at what a device is, from its type, name and model, after the legacy engine's
// `classifyDevices` (engine_base.js): the Hub's devices carry no category. Each word here counts
// in any field, so a device named "Streaming Box" is a source, as a person would read it.
const DISPLAY = /tv|television|projector|display|samsung|lg|sony|oled/;
const AUDIO = /receiver|stereo|soundbar|audio|amplifier|avr|denon|yamaha|sonos|marantz|onkyo|bose/;
const SOURCE =
  /streaming|game|cable|satellite|settop|media|dvd|bluray|cd|tuner|apple|roku|shield|fire|chromecast|kodi|playstation|xbox|nintendo|tivo/;

function describes(pattern: RegExp, device: Device): boolean {
  return pattern.test(`${device.type} ${device.name} ${device.model ?? ''}`.toLowerCase());
}

/** The devices of each kind of device. */
export type DeviceKinds = Record<'display' | 'audio' | 'source', readonly Device[]>;

/** The devices in the order each kind of key tries them; every device comes last. */
export function rankDevices(
  devices: readonly Device[],
  kinds: DeviceKinds,
): Record<DeviceRank, Device[]> {
  const { display, audio, source } = kinds;
  const unique = (...lists: (readonly Device[])[]) => [...new Set([...lists.flat(), ...devices])];
  return {
    nav: unique(source, display, audio),
    audio: unique(audio, display),
    display: unique(display, audio, source),
  };
}

/**
 * The command each key sends, from the devices of the remote: the first device of the key's
 * rank that has one of its names. Each command goes to one key only, except explicit page keys, which may also be
 * used as the legacy channel fallback.
 */
export function bindKeys(devices: readonly Device[]): KeyBindings {
  const of = (pattern: RegExp) => devices.filter((device) => describes(pattern, device));
  return bindRanked(
    rankDevices(devices, { display: of(DISPLAY), audio: of(AUDIO), source: of(SOURCE) }),
  );
}

/** {@link bindKeys}, from devices already in the order each kind of key tries them. */
export function bindRanked(ranked: Record<DeviceRank, readonly Device[]>): KeyBindings {
  const taken = new Set<string>();
  const bindings: KeyBindings = {};
  for (const [role, spec] of Object.entries(ROLES) as [KeyRole, RoleSpec][]) {
    for (const device of ranked[spec.rank]) {
      const command = spec.names
        .map((name) => commandNamed(device, name))
        .find((found) => found !== undefined);
      if (command === undefined) continue;
      const key = `${device.id}\n${command.name}`;
      if (!taken.has(key) || role === 'pageUp' || role === 'pageDown') {
        taken.add(key);
        bindings[role] = { device, command };
      }
      break;
    }
  }
  return bindings;
}

// Names a held key never repeats with (legacy `isRepeatableCommand`): toggles, confirmations and
// menus, which would fire again and again.
const FIRES_ONCE =
  /^(power(on|off)?|mute|select|ok|enter|input|source|inputnext|menu|home|back|exit|return|play|pause|playpause|stop|record)(toggle)?$/;
const REPEATS =
  /^(up|down|left|right)$|direction|cursor|arrow|dpad|page(up|down)|fastforward|rewind|scan(forward|reverse)|skip(forward|backward|back)|step(forward|back)|^(ff|rew)$|^[▲▼◀▶]$/;
const STEPS = /vol|chan|^ch/;

function repeatsByName(text: string): boolean {
  return REPEATS.test(text) || (STEPS.test(text) && /up|down|\+|-/.test(text));
}

/**
 * Whether a held key repeats the command (docs/UI_DESIGN.md 10.1): as its hold behaviour says
 * (docs/API.md 3.5), else as the legacy remote guessed from its name or caption: volume, channel,
 * arrows and seeking repeat, toggles do not.
 */
export function holdRepeats(command: DeviceCommand, caption = ''): boolean {
  if (command.commandClass === 'repeatable') return true;
  if (command.commandClass === 'fire_once') return false;
  // A dash stays: `Vol-` is a step down.
  const fold = (text: string) => text.toLowerCase().replace(/[\s_]/g, '');
  const name = fold(command.name);
  if (FIRES_ONCE.test(name)) return false;
  return repeatsByName(name) || repeatsByName(fold(caption));
}

/**
 * {@link holdRepeats} for what a key sends: a step that changes a slider (docs/API.md 12.4) goes on
 * changing it whatever the command is named, a thermostat's target once per press. A Combined
 * device's command names its slider only with all `devices`; the Hub keeps the rule without them.
 */
export function bindingRepeats(
  { device, command, by }: KeyBinding,
  caption = '',
  devices: readonly Device[] = [device],
): boolean {
  if (by === undefined) return holdRepeats(command, caption);
  if (command.commandClass === 'fire_once') return false;
  const spec = haValueSpec(device, command, devices);
  return spec === null || changeRepeats(spec);
}

/**
 * A device's command for a digit: `1`, `Number1`, `Num1` or `Digit1` (the legacy keypad's
 * names); the Hub has no alias of its own for digits.
 */
export function digitCommand(device: Device, digit: number): DeviceCommand | undefined {
  const pattern = new RegExp(`^(num|number|digit)?${digit}$`);
  return device.commands
    .map(commandOf)
    .find((command) => pattern.test(command.name.toLowerCase().replace(/[\s_-]/g, '')));
}

/** The devices the number pad can send to: those with a command for a digit. */
export function numberDevices(devices: readonly Device[]): Device[] {
  const digits = Array.from({ length: 10 }, (_, digit) => digit);
  return devices.filter((device) =>
    digits.some((digit) => digitCommand(device, digit) !== undefined),
  );
}
