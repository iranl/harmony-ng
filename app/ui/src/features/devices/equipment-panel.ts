import { t } from '../../lib/i18n/index.svelte';
import { commandOf } from '../../lib/services/devices';
import { isMacro } from '../../lib/services/commands';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { commandTransport } from './devices';
import { fillPattern } from '../../lib/router/match';

export type Equipment =
  'receiver' | 'projector' | 'disc' | 'console' | 'display' | 'player' | 'other';
export type Group =
  | 'sources'
  | 'sound'
  | 'levels'
  | 'picture'
  | 'disc'
  | 'playback'
  | 'navigation'
  | 'game'
  | 'tuner'
  | 'channels'
  | 'digits'
  | 'presets'
  | 'tools'
  | 'other'
  | 'power'
  | 'volume'
  | 'zone';
export interface Control {
  command: DeviceCommand;
  label: string;
  slot: number;
  token: string;
}
export interface Section {
  group: Group;
  zone: string;
  keys: Control[];
}
export interface Panel {
  kind: Equipment;
  sections: Section[];
  count: number;
}

function infrared(device: Device, command: DeviceCommand) {
  return (
    !isMacro(command) &&
    !command.isMacro &&
    command.name.trim() !== '' &&
    commandTransport(device, command) === 'ir' &&
    !command.ha
  );
}

/** Never infer what to send. Route each key to the original inventory object. */
export function equipmentPath(device: Device): string {
  const controls = device.commands.some((c) => infrared(device, commandOf(c)));
  return fillPattern(controls ? '/devices/:id/controls' : '/devices/:id', { id: device.id });
}

function token(name: string) {
  return name
    .trim()
    .replace(/^key[_\s-]+/i, '')
    .replace(/\+$/, 'up')
    .replace(/[-−]$/, 'down')
    .toLowerCase()
    .replace(/[^\p{L}\p{N}]/gu, '');
}

export function equipmentKind(device: Device): Equipment {
  const splitCamel = (value: string | undefined) =>
    (value ?? '').replace(/([a-z0-9])([A-Z])/g, '$1 $2').replace(/([A-Z])([A-Z][a-z])/g, '$1 $2');
  const text = [device.type, device.name, device.model].map(splitCamel).join(' ').toLowerCase();
  if (/\b(projector|beamer)\b/.test(text)) return 'projector';
  if (/\b(xbox|playstation|ps[345]|console|nintendo)\b/.test(text)) return 'console';
  if (/\b(blu[ -]?ray|bdp|dvd|uhd player|disc player)\b/.test(text)) return 'disc';
  if (
    /\b(apple tv|roku|shield|fire ?tv|streamer|chromecast|media ?player|set[- ]?top)\b/.test(text)
  )
    return 'player';
  if (
    /\b(avr\d*|amplifier|amp|sound ?bar|stereo|preamp|av ?receiver|receiver|str-[ad]|rx-[av]|tx-[nr])/.test(
      text,
    )
  )
    return 'receiver';
  const names = new Set(device.commands.map((c) => token(commandOf(c).name)));
  if (names.has('dynamiciris') || names.has('lensshift') || names.has('ecoblank'))
    return 'projector';
  if (
    names.has('ampmenu') ||
    names.has('puredirect') ||
    names.has('soundmode') ||
    names.has('zone2on') ||
    names.has('bassup')
  )
    return 'receiver';
  if (names.has('chapterprev') || names.has('popupmenu') || names.has('topmenu')) return 'disc';
  if (/\b(tv|television|display|oled|monitor)\b/.test(text) || names.has('picturemode'))
    return 'display';
  return 'other';
}

const names: Record<string, string> = {
  '3d': '3D',
  bddvd: 'BD / DVD',
  bd: 'BD',
  bluray: 'Blu-ray',
  satcatv: 'SAT / CATV',
  cblsat: 'CBL / SAT',
  sacdcd: 'SA-CD / CD',
  tv: 'TV',
  dvd: 'DVD',
  cd: 'CD',
  aux: 'AUX',
  fm: 'FM',
  am: 'AM',
  usb: 'USB',
  phono: 'Phono',
  bluetooth: 'Bluetooth',
  hdmi: 'HDMI',
  cbl: 'CBL',
  arc: 'ARC',
  earc: 'eARC',
  dvr: 'DVR',
  dynamiceq: 'Dynamic EQ',
  hdr: 'HDR',
  dtsx: 'DTS:X',
  stbdvr: 'STB / DVR',
};
function caption(raw: string) {
  const text = raw
    .trim()
    .replace(/^key[_\s-]+/i, '')
    .replace(/[_\s]+/g, ' ')
    .replace(/([a-z0-9])([A-Z])/g, '$1 $2')
    .replace(/^zone([1-9])/i, (_, n: string) => t('equipment.zone', { number: n }))
    .replace(/([A-Z])([A-Z][a-z])/g, '$1 $2');
  const key = token(raw);
  if (key === 'tuner') return t('equipment.tuner');
  if (key === 'mediaplayer') return t('equipment.player');
  return Object.hasOwn(names, key)
    ? names[key]
    : text.replace(
        /\b(hdmi|aux|av|usb|optical)(\d+)\b/i,
        (_, prefix: string, num: string) => prefix.toUpperCase() + ' ' + num,
      ) || raw;
}

const types: [Group, RegExp][] = [
  ['power', /^(power|poweron|poweroff|powertoggle|standby|systempower|mainpoweron|mainpoweroff)$/],
  ['volume', /^(master|main)?(vol(ume)?(up|down|plus|minus)|mute(toggle|on|off)?)$/],
  ['digits', /^(digit|number|num)?\d$/],
  [
    'navigation',
    /^(direction|cursor|dpad|arrow)?(up|down|left|right)$|^(select|enter|ok|home|back|exit|return|menu|setup|ampmenu|options|info|display|tools)$/,
  ],
  [
    'levels',
    /^(bass|treble|subwoofer|swlevel|sub(?:level|vol|gain)?(?:up|down|plus|minus)?$|lfe|cent(er|re)|balance|tone|surroundlevel|channel(level|trim)|dialog|speakerlevel|rearlevel|lip(sync)?|audiodelay)/,
  ],
  [
    'sound',
    /^(2ch|multich|stereo|direct$|puredirect|pureaudio|sound|surround|frontsurround|listening|music|movie$|cinema(dsp)?$|dsp|dolby|atmos|dts|thx|allch|enhancer|prologic|night|audyssey|dynamiceq|dynamicvolume|dialogue|virtual|neural|audio(mode|format)|eq|straight|concert|hall|standard$)/,
  ],
  [
    'picture',
    /^(hdr|3d|picture|color|colour|aspect|cinemamaster|brightness|contrast|lens|sharpness|keystone|lightmode|lamp|zoom|focus|testpattern|ecoblank|dynamiciris|gamma|videomode|blacklevel|screen|motion|resolution|backlight)/,
  ],
  [
    'disc',
    /^(topmenu|popup|submenu|eject|openclose|chapter|subtitle|angle|disc|audio$|repeat|shuffle|title|tray|audio(track|language))/,
  ],
  ['tuner', /^(tune|radio|preset|band|memory|seek|station|fmam|scan|dab)/],
  [
    'playback',
    /^(play|pause|stop|fastforward|skip|next|previous|prev|track|rewind|replay|ffwd|record|step|forward|reverse|rew$)/,
  ],
  [
    'channels',
    /^(channel|chup|chdown|lastchannel|guide|oneguide|livetv|tvlistings|dvr|list$|epg|page|red$|green$|blue$|yellow$|fav)/,
  ],
  [
    'game',
    /^(a|b|x|y|l[123]|r[123]|ps|xbox|start|triangle|square|cross|circle|selectbutton|view)$/,
  ],
  ['presets', /^(quickselect|smartselect|scene|macro|favorite|favourite)/],
  [
    'sources',
    /^(input|source|hdmi|optical|digitalinput|av\d|component|aux|video\d|audio\d|linein|coax|phono|usbin)/,
  ],
  [
    'tools',
    /^(sleep|dimmer|eco|displaymode|settings|option|timer|light|help|tools|clock|clear|osd)/,
  ],
];

function classify(code: string, kind: Equipment): Group {
  if (
    kind === 'receiver' &&
    /^(cblsat|sacdcd|dvd|cd|bd|bddvd|tv|tvaudio|game|bluetooth|tuner|fm|am|usb|network|net|video|mediaplayer|bluray|vcr|sat|satcatv|media(box)?|appleTV|airplay|auxiliary|tvcd)$/i.test(
      code,
    )
  )
    return 'sources';
  if (kind === 'projector' && /^(game|cinema|movie)$/.test(code)) return 'picture';
  if (kind !== 'console' && /^(a|b|x|y|start|view)$/.test(code)) return 'other';
  return types.find(([, regex]) => regex.test(code))?.[0] ?? 'other';
}
const priority: Group[] = [
  'volume',
  'sources',
  'sound',
  'levels',
  'presets',
  'picture',
  'disc',
  'game',
  'playback',
  'navigation',
  'zone',
  'tuner',
  'channels',
  'digits',
  'power',
  'tools',
  'other',
];

export function panelFor(device: Device): Panel | null {
  const kind = equipmentKind(device);
  const groups = new Map<string, Section>();
  const inputs = new Map((device.inputs ?? []).map((i) => [i.command, i.name]));
  let count = 0;
  const movieAndMusic =
    device.commands.some((c) => token(commandOf(c).name) === 'movie') &&
    device.commands.some((c) => token(commandOf(c).name) === 'music');
  device.commands.forEach((c, slot) => {
    const command = commandOf(c);
    if (!infrared(device, command)) return;
    const raw = command.name;
    const code = token(raw);
    const zone = /^(?:zone|z)([1-9])(?=[a-z])|(?:zone|z)([1-9])$/.exec(code);
    const number = zone?.[1] ?? zone?.[2] ?? '';
    const input = inputs.get(raw);
    const group = number
      ? 'zone'
      : input || command.class === 'input'
        ? 'sources'
        : movieAndMusic && code === 'game'
          ? 'sound'
          : classify(code, kind);
    const id = group + number;
    let section = groups.get(id);
    if (!section) {
      section = { group, zone: number, keys: [] };
      groups.set(id, section);
    }
    const strip =
      group === 'sources'
        ? /^(?:input|source)(?:select)?[\s_:-]*/i
        : group === 'sound'
          ? /^soundmode[\s_:-]*/i
          : null;
    const short = strip ? raw.replace(strip, '') : raw;
    const label = input || caption(short || raw);
    section.keys.push({ command, slot, token: code, label });
    count++;
  });
  if (!count) return null;
  // A single vague label such as Focus on a lamp does not justify a picture section.
  if (
    kind === 'other' &&
    !groups.has('sources') &&
    !groups.has('volume') &&
    !groups.has('navigation') &&
    !groups.has('power') &&
    Array.from(groups.values()).every(
      (s) => s.group === 'other' || (s.keys.length === 1 && !s.zone),
    )
  ) {
    const keys = Array.from(groups.values())
      .flatMap((s) => s.keys)
      .sort((a, b) => a.slot - b.slot);
    groups.clear();
    groups.set('other', { group: 'other', zone: '', keys });
  }
  const sections = Array.from(groups.values()).sort(
    (a, b) =>
      priority.indexOf(a.group) - priority.indexOf(b.group) || Number(a.zone) - Number(b.zone),
  );
  for (const section of sections) {
    const labels = new Set<string>();
    const dupes = new Set<string>();
    for (const key of section.keys) {
      if (labels.has(key.label)) dupes.add(key.label);
      labels.add(key.label);
    }
    for (const key of section.keys) if (dupes.has(key.label)) key.label = key.command.name;
    if (section.group === 'digits')
      section.keys.sort(
        (a, b) => (Number(a.token.slice(-1)) || 10) - (Number(b.token.slice(-1)) || 10),
      );
    if (section.group === 'volume')
      section.keys.sort((a, b) => volumeRank(a.token) - volumeRank(b.token));
  }
  return { kind, sections, count };
}

export function volumeRank(code: string): number {
  return /(down|minus)$/.test(code) ? -1 : /(up|plus)$/.test(code) ? 1 : 0;
}

/** Pair only unambiguous steps in the same section. A single direction remains a normal button. */
export function stepsFor(section: Section) {
  const rows: { name: string; down: Control; up: Control }[] = [];
  const pad = section.group === 'navigation' ? navigationPad(section.keys) : [];
  const taken = new Set<Control>(pad);
  if (['levels', 'zone', 'tuner', 'picture', 'other'].includes(section.group)) {
    const candidates = new Map<string, { up: Control[]; down: Control[] }>();
    for (const key of section.keys) {
      const parts = /^(.+?)(up|down|plus|minus)$/.exec(key.token);
      if (!parts) continue;
      const pair = candidates.get(parts[1]) ?? { down: [], up: [] };
      if (parts[2] === 'up' || parts[2] === 'plus') pair.up.push(key);
      else pair.down.push(key);
      candidates.set(parts[1], pair);
    }
    for (const pair of candidates.values()) {
      if (pair.down.length !== 1 || pair.up.length !== 1) continue;
      const down = pair.down[0],
        up = pair.up[0];
      const name = up.label.replace(/\s*(?:up|plus|\+)$/i, '').trim();
      if (!name || name === up.label) continue;
      rows.push({ name, down, up });
      taken.add(up);
      taken.add(down);
    }
  }
  return { pad, rows, buttons: section.keys.filter((k) => !taken.has(k)) };
}

/** Only draw the directional cross when all five commands exist. A partial set stays in the grid. */
function navigationPad(keys: Control[]) {
  const pad: Control[] = [];
  for (const name of ['up', 'left', 'ok', 'right', 'down']) {
    const key = keys.find((c) =>
      name === 'ok'
        ? /^(select|enter|ok)$/.test(c.token)
        : c.token.replace(/^(direction|cursor|dpad|arrow)/, '') === name,
    );
    if (!key) return [];
    pad.push(key);
  }
  return pad;
}
