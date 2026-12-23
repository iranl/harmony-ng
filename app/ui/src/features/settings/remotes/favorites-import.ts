import type { OnlineIconItem } from '../../../lib/icons/onlineCatalog';
import { commandStep, isMacro, macroTargets, MACRO_LIMITS } from '../../../lib/services/commands';
import type { DeviceCommand, MacroStep } from '../../../lib/services/types';
import { MAX_LABEL_LENGTH, MAX_SCREEN_BUTTONS, type ScreenButton } from './screen-buttons';

/**
 * Bulk import of an activity's favourites from a channel list (docs/UI_INVENTORY.md 11.3.21): one
 * favourite a channel, each bound to a sequence of the channel device that sends the channel's
 * digits (docs/API.md 3.5), named "Channel <number>". Nothing new on the Hub: the sequences are
 * the device's own, the favourites the map's. Pure functions; the sheet keeps the state.
 */

/** One channel of the list, as read. */
export interface ChannelLine {
  /** The line it came from, counted from 1. */
  readonly line: number;
  /** Digits only; empty when the line has no channel number. */
  readonly channel: string;
  readonly label: string;
  /** An icon id of the third column; never a picture address. */
  readonly icon?: string;
}

/** Its problem, when it is not imported. */
export type ChannelProblem = 'no_number' | 'too_long' | 'duplicate' | 'over_limit';

export interface PlannedChannel extends ChannelLine {
  readonly problem: ChannelProblem | null;
}

/** Wait between two digits, in ms: a receiver takes them as one number. */
export const DIGIT_GAP_MS = 300;

/** The sequence name of a channel, which an import of the same channel finds again. */
export const channelMacroName = (channel: string): string => `Channel ${channel}`;

const SEPARATOR = /\s*[,;\t|]\s*/;
const ICON_ID = /^[\w.:-]{1,64}$/;
const DIGITS = /^\d+$/;

const cut = (text: string): string => Array.from(text.trim()).slice(0, MAX_LABEL_LENGTH).join('');

/** `name` without surrounding quotes, as a CSV export writes it. */
const unquote = (text: string): string =>
  text
    .trim()
    .replace(/^"(.*)"$/, '$1')
    .trim();

/** The digits of a channel field ("101", "Ch 7", "007"), empty for none. */
function channelOf(field: string): string {
  const digits = unquote(field).replace(/^(?:ch(?:annel)?\.?\s*)/i, '');
  return DIGITS.test(digits) ? digits : '';
}

/** An M3U playlist's channels: `#EXTINF:-1 tvg-chno="101" ...,Name`. */
function readM3u(lines: readonly string[]): ChannelLine[] {
  const out: ChannelLine[] = [];
  lines.forEach((text, index) => {
    if (!/^#EXTINF:/i.test(text)) return;
    const comma = text.lastIndexOf(',');
    const label = cut(comma < 0 ? '' : text.slice(comma + 1));
    const number = /tvg-chno="([^"]*)"/i.exec(text)?.[1] ?? '';
    out.push({ line: index + 1, channel: channelOf(number), label });
  });
  return out;
}

/**
 * The channels of a pasted list or file: an M3U playlist, or one channel a line as
 * `number,name[,icon]` (a comma, semicolon, tab or bar between), or `name,number` when the first
 * field holds no number. Empty lines, `#` comments and a header line are skipped.
 */
export function parseChannelList(text: string): ChannelLine[] {
  const lines = text.replace(/^\uFEFF/, '').split(/\r\n|\r|\n/);
  if (lines.some((line) => /^#EXTM3U/i.test(line.trim()))) return readM3u(lines);
  const out: ChannelLine[] = [];
  lines.forEach((raw, index) => {
    const text = raw.trim();
    if (!text || text.startsWith('#')) return;
    const fields = text.split(SEPARATOR);
    let channel = channelOf(fields[0] ?? '');
    let label = unquote(fields[1] ?? '');
    const iconField = unquote(fields[2] ?? '');
    if (!channel && fields.length > 1 && channelOf(fields[1] ?? '')) {
      channel = channelOf(fields[1] ?? '');
      label = unquote(fields[0] ?? '');
    } else if (!channel && fields.length === 1) {
      // "101 BBC One": the number, a space, the name
      const spaced = /^(\d+)\s+(.+)$/.exec(text);
      if (spaced) [channel, label] = [spaced[1]!, spaced[2]!];
    }
    // A line without a number shows its first field
    if (!channel) label = unquote(fields[0] ?? '') || label;
    // A header ("Number,Name") has no number and is not reported
    if (!channel && out.length === 0 && /^[a-z #._-]+$/i.test(fields.join(''))) return;
    out.push({
      line: index + 1,
      channel,
      label: cut(label || channel),
      ...(iconField && ICON_ID.test(iconField) && { icon: iconField }),
    });
  });
  return out;
}

/** The longest channel a sequence holds: digits, the waits between them and an optional Enter. */
export function maxChannelDigits(enter: boolean): number {
  // n digits + (n - 1) waits [+ 1 wait + Enter] <= the step limit
  return Math.floor((MACRO_LIMITS.steps + 1 - (enter ? 2 : 0)) / 2);
}

/**
 * Each line with its problem: no number, more digits than a sequence holds, a channel listed
 * before, or past the favourites the activity has room for (`room`).
 */
export function planChannels(
  lines: readonly ChannelLine[],
  room: number,
  enter: boolean,
): PlannedChannel[] {
  const seen = new Set<string>();
  const max = maxChannelDigits(enter);
  let taken = 0;
  return lines.map((line) => {
    let problem: ChannelProblem | null = null;
    if (!line.channel) problem = 'no_number';
    else if (line.channel.length > max) problem = 'too_long';
    else if (seen.has(line.channel)) problem = 'duplicate';
    else if (taken >= room) problem = 'over_limit';
    if (!problem) {
      seen.add(line.channel);
      taken++;
    }
    return { ...line, problem };
  });
}

/** The favourites an activity has room for after the import: all of them when it replaces. */
export const favoritesRoom = (current: number, replace: boolean): number =>
  Math.max(0, MAX_SCREEN_BUTTONS.favorites - (replace ? 0 : current));

/** The names the Hub takes for a digit and for Enter (k_button_aliases in rf_keymap.c). */
const DIGIT_NAMES = (digit: string): string[] => [`number${digit}`, digit];
const ENTER_NAMES = ['numberenter', 'enter', 'ent', '#'];

/** The device command a name list picks, case not significant; never a sequence. */
function pick(commands: readonly DeviceCommand[], names: readonly string[]): DeviceCommand | null {
  for (const name of names) {
    const found = commands.find((command) => command.name.toLowerCase() === name);
    if (found) return found;
  }
  return null;
}

/** The device's digit commands, 0 to 9, or null when one is missing; and its Enter command. */
export function channelKeys(commands: readonly DeviceCommand[]): {
  digits: DeviceCommand[] | null;
  enter: DeviceCommand | null;
} {
  const targets = macroTargets(commands);
  const digits = Array.from({ length: 10 }, (_, d) => pick(targets, DIGIT_NAMES(String(d))));
  return {
    digits: digits.every((command) => command !== null) ? (digits as DeviceCommand[]) : null,
    enter: pick(targets, ENTER_NAMES),
  };
}

/** The steps of a channel's sequence: each digit, a wait between them, then Enter when given. */
export function channelSteps(
  channel: string,
  digits: readonly DeviceCommand[],
  enter: DeviceCommand | null,
): MacroStep[] {
  const steps: MacroStep[] = [];
  for (const char of channel) {
    if (steps.length) steps.push({ type: 'delay', delay: DIGIT_GAP_MS });
    steps.push(commandStep(digits[Number(char)]!));
  }
  if (enter) steps.push({ type: 'delay', delay: DIGIT_GAP_MS }, commandStep(enter));
  return steps;
}

/** The commands a step list sends, in order, as one comparable string (waits left out). */
const stepKey = (steps: readonly MacroStep[] | undefined): string =>
  (steps ?? [])
    .filter((step) => step.type === 'command')
    .map((step) => (step.command ?? '').toLowerCase())
    .join('>');

/**
 * Whether the device already has the channel's sequence, as an earlier import made it: its name
 * and the commands it sends. Another sequence of that name is replaced by the import.
 */
export function hasChannelMacro(
  commands: readonly DeviceCommand[],
  channel: string,
  steps: readonly MacroStep[],
): boolean {
  const name = channelMacroName(channel).toLowerCase();
  return commands.some(
    (command) =>
      isMacro(command) &&
      command.name.toLowerCase() === name &&
      stepKey(command.macroSteps) === stepKey(steps),
  );
}

/** The favourite of an imported channel: its label, its icon, the sequence of the device. */
export function channelFavorite(line: ChannelLine, deviceId: string): ScreenButton {
  return {
    label: line.label || line.channel,
    deviceId,
    command: channelMacroName(line.channel),
    ...(line.icon && { icon: line.icon }),
  };
}

/** The activity's favourites after the import: added after the present ones, or in their place. */
export function importedFavorites(
  current: readonly ScreenButton[],
  added: readonly ScreenButton[],
  replace: boolean,
): ScreenButton[] {
  return [...(replace ? [] : current), ...added].slice(0, MAX_SCREEN_BUTTONS.favorites);
}

/** Picture quality a channel name may end with ("BBC One HD"), left out when matching. */
const QUALITY = /(?:uhd|fhd|hd|sd|4k)$/;

/** A name as the icon match compares it: letters and digits, lower case, no accents. */
export function iconKey(text: string): string {
  return text
    .normalize('NFKD')
    .replace(/[̀-ͯ]/g, '')
    .toLowerCase()
    .replace(/&/g, 'and')
    .replace(/\+/g, 'plus')
    .replace(/[^a-z0-9]/g, '');
}

/** The catalog's icons by name key: name, aliases, and each without its quality ending. */
export type IconIndex = ReadonlyMap<string, readonly OnlineIconItem[]>;

export function buildIconIndex(items: readonly OnlineIconItem[]): IconIndex {
  const index = new Map<string, OnlineIconItem[]>();
  const add = (key: string, item: OnlineIconItem) => {
    if (key.length < 2) return;
    const list = index.get(key);
    if (!list) index.set(key, [item]);
    else if (!list.includes(item)) list.push(item);
  };
  for (const item of items) {
    for (const name of [item.name, ...(item.aliases ?? [])]) {
      const key = iconKey(name);
      add(key, item);
      add(key.replace(QUALITY, ''), item);
    }
  }
  return index;
}

/**
 * How well an icon suits a channel, lower is better: a TV logo of the chosen country first, then a
 * picon, then a TV logo of another country, then a brand icon; a name that matches only without
 * its quality ending comes after every full match.
 */
function iconRank(item: OnlineIconItem, key: string, country: string): number {
  const exact = iconKey(item.name) === key || (item.aliases ?? []).some((a) => iconKey(a) === key);
  const source =
    item.source === 'tv-logos'
      ? country && item.country === country
        ? 0
        : country
          ? 2
          : 1
      : item.source === 'picons'
        ? 1
        : 3;
  return (exact ? 0 : 10) + source;
}

/** The catalog icon of a channel name, or null: a match of the whole name, never a part of it. */
export function matchChannelIcon(
  index: IconIndex,
  label: string,
  country = '',
): OnlineIconItem | null {
  const key = iconKey(label);
  const found = [...(index.get(key) ?? []), ...(index.get(key.replace(QUALITY, '')) ?? [])];
  if (!found.length) return null;
  return found.reduce((best, item) =>
    iconRank(item, key, country) < iconRank(best, key, country) ? item : best,
  );
}
