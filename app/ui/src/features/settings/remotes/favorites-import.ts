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
  /**
   * The third field, a candidate icon: the sheet keeps it only when the Hub has that icon
   * ({@link knownIcon}). Never a picture address.
   */
  readonly icon?: string;
}

/** Its problem, when it is not imported. */
export type ChannelProblem = 'no_number' | 'too_long' | 'duplicate' | 'over_limit' | 'name_taken';

export interface PlannedChannel extends ChannelLine {
  readonly problem: ChannelProblem | null;
}

/** Wait between two digits, in ms: a receiver takes them as one number. */
export const DIGIT_GAP_MS = 300;

/** The sequence name of a channel, which an import of the same channel finds again. */
export const channelMacroName = (channel: string): string => `Channel ${channel}`;

const SEPARATORS = [',', ';', '\t', '|'] as const;
const ICON_ID = /^[\w.:-]{1,64}$/;
const DIGITS = /^\d+$/;

const cut = (text: string): string => Array.from(text.trim()).slice(0, MAX_LABEL_LENGTH).join('');

/** `name` without surrounding quotes, as a CSV export writes it. */
const unquote = (text: string): string =>
  text
    .trim()
    .replace(/^"(.*)"$/, '$1')
    .trim();

/**
 * A line's fields at `separator`, as a CSV export writes them: a field in quotes may hold the
 * separator, and `""` in it is one quote. Fields are trimmed.
 */
export function splitFields(line: string, separator: string): string[] {
  const fields: string[] = [];
  let field = '';
  let quoted = false;
  let started = false; // the field so far is only spaces: a quote there opens it
  for (let i = 0; i < line.length; i++) {
    const char = line[i]!;
    if (quoted) {
      if (char === '"' && line[i + 1] === '"') {
        field += '"';
        i++;
      } else if (char === '"') {
        quoted = false;
      } else {
        field += char;
      }
    } else if (char === '"' && !started) {
      quoted = true;
      started = true;
      field = '';
    } else if (char === separator) {
      fields.push(field.trim());
      field = '';
      started = false;
    } else {
      field += char;
      if (char.trim()) started = true;
    }
  }
  fields.push(field.trim());
  return fields;
}

/** The list's separator: the one that splits the most of its first lines (a comma when none does). */
function listSeparator(lines: readonly string[]): string {
  const sample = lines.filter((line) => line && !line.startsWith('#')).slice(0, 20);
  let best: string = ',';
  let most = 0;
  for (const separator of SEPARATORS) {
    const count = sample.filter((line) => splitFields(line, separator).length > 1).length;
    if (count > most) [best, most] = [separator, count];
  }
  return best;
}

/** The digits of a channel field ("101", "Ch 7", "007"), empty for none. */
function channelOf(field: string): string {
  const digits = unquote(field).replace(/^(?:ch(?:annel)?\.?\s*)/i, '');
  return DIGITS.test(digits) ? digits : '';
}

/** The text after the first comma outside quotes (an M3U title), '' when there is none. */
function afterFirstComma(text: string): string {
  let quoted = false;
  for (let i = 0; i < text.length; i++) {
    if (text[i] === '"') quoted = !quoted;
    else if (text[i] === ',' && !quoted) return text.slice(i + 1);
  }
  return '';
}

/** An M3U playlist's channels: `#EXTINF:-1 tvg-chno="101" ...,Name`. */
function readM3u(lines: readonly string[]): ChannelLine[] {
  const out: ChannelLine[] = [];
  lines.forEach((text, index) => {
    if (!/^#EXTINF:/i.test(text)) return;
    const label = cut(afterFirstComma(text));
    const number = /tvg-chno="([^"]*)"/i.exec(text)?.[1] ?? '';
    out.push({ line: index + 1, channel: channelOf(number), label });
  });
  return out;
}

/**
 * The channels of a pasted list or file: an M3U playlist, or one channel a line as
 * `number,name[,icon]` (a comma, semicolon, tab or bar between, the same in the whole list; a
 * field in quotes may hold it), or `name,number` when the second column holds more numbers ("7" or
 * "Ch 7") than the first, or as many and more of only digits (decided once for the whole list:
 * "Channel 4,104" is 104). A line has its number in the other column only when its own holds text
 * without a digit. Empty lines, `#` comments and a header as the first line are skipped.
 */
export function parseChannelList(text: string): ChannelLine[] {
  const lines = text
    .replace(/^\uFEFF/, '')
    .split(/\r\n|\r|\n/)
    .map((line) => line.trim());
  if (lines.some((line) => /^#EXTM3U/i.test(line))) return readM3u(lines);
  const separator = listSeparator(lines);
  const rows = lines
    .map((text, index) => ({ line: index + 1, fields: splitFields(text, separator) }))
    .filter((_, index) => lines[index] && !lines[index]!.startsWith('#'));
  // A header ("Number,Name") is the first line, has no number and is not reported
  const first = rows[0]?.fields ?? [];
  if (
    !first.some((field) => channelOf(field)) &&
    /^[a-z #._-]+$/i.test(first.join('')) &&
    first.length > 1
  )
    rows.shift();
  /** How many more lines have such a field in the second column than in the first */
  const lead = (test: (field: string) => boolean) =>
    rows.reduce(
      (sum, { fields }) =>
        fields.length > 1 ? sum + Number(test(fields[1]!)) - Number(test(fields[0]!)) : sum,
      0,
    );
  const nameFirst =
    (lead((field) => channelOf(field) !== '') || lead((field) => DIGITS.test(unquote(field)))) > 0;
  return rows.map(({ line, fields }) => {
    const own = fields[nameFirst ? 1 : 0] ?? '';
    let channel = channelOf(own);
    let label = fields[nameFirst ? 0 : 1] ?? '';
    const iconField = fields[2] ?? '';
    if (own && !/\d/.test(own) && channelOf(label)) {
      // a line in the other order than the list's
      channel = channelOf(label);
      label = own;
    } else if (!channel && fields.length === 1) {
      // "101 BBC One": the number, a space, the name
      const spaced = /^(\d+)\s+(.+)$/.exec(fields[0] ?? '');
      if (spaced) [channel, label] = [spaced[1]!, spaced[2]!];
    }
    // A line without a number shows its first field
    if (!channel) label = (fields[0] ?? '') || label;
    return {
      line,
      channel,
      label: cut(label || channel),
      ...(iconField && ICON_ID.test(iconField) && { icon: iconField }),
    };
  });
}

/**
 * The Hub's file of an icon a list names: the name as the Hub has it, or without the file's
 * ending (`bbc1` for `bbc1.png`); undefined when the Hub has no such icon.
 */
export function knownIcon(name: string | undefined, known: readonly string[]): string | undefined {
  if (!name) return undefined;
  const wanted = name.toLowerCase();
  return known.find(
    (file) =>
      file.toLowerCase() === wanted || file.toLowerCase().replace(/\.[a-z0-9]+$/, '') === wanted,
  );
}

/**
 * A list file's text: UTF-16 by its byte order mark ("Unicode Text" of Excel), else UTF-8, else
 * Windows-1252 (Excel's plain "CSV" on Windows), which a UTF-8 reading would garble.
 */
export function decodeListFile(bytes: Uint8Array): string {
  if (bytes[0] === 0xff && bytes[1] === 0xfe) return new TextDecoder('utf-16le').decode(bytes);
  if (bytes[0] === 0xfe && bytes[1] === 0xff) return new TextDecoder('utf-16be').decode(bytes);
  try {
    return new TextDecoder('utf-8', { fatal: true }).decode(bytes);
  } catch {
    return new TextDecoder('windows-1252').decode(bytes);
  }
}

/** The longest channel a sequence holds: digits, the waits between them and an optional Enter. */
export function maxChannelDigits(enter: boolean): number {
  // n digits + (n - 1) waits [+ 1 wait + Enter] <= the step limit
  return Math.floor((MACRO_LIMITS.steps + 1 - (enter ? 2 : 0)) / 2);
}

/**
 * Each line with its problem: no number, more digits than a sequence holds, a channel listed
 * before, a command of the device that has the sequence's name and is no sequence (a save would
 * turn it into one: its learned code would be lost), or past the favourites the activity has room
 * for (`room`).
 */
export function planChannels(
  lines: readonly ChannelLine[],
  room: number,
  enter: boolean,
  commands: readonly DeviceCommand[] = [],
): PlannedChannel[] {
  const seen = new Set<string>();
  const max = maxChannelDigits(enter);
  let taken = 0;
  return lines.map((line) => {
    let problem: ChannelProblem | null = null;
    if (!line.channel) problem = 'no_number';
    else if (line.channel.length > max) problem = 'too_long';
    else if (seen.has(line.channel)) problem = 'duplicate';
    else if (nameTaken(commands, line.channel)) problem = 'name_taken';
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

const named = (commands: readonly DeviceCommand[], channel: string) => {
  const name = channelMacroName(channel).toLowerCase();
  return commands.filter((command) => command.name.toLowerCase() === name);
};

/** Whether a command of the device that is no sequence has the channel's sequence name. */
export function nameTaken(commands: readonly DeviceCommand[], channel: string): boolean {
  return named(commands, channel).some((command) => !isMacro(command));
}

/** The device's sequence of the channel's name, if it has one. */
export function channelMacro(
  commands: readonly DeviceCommand[],
  channel: string,
): DeviceCommand | undefined {
  return named(commands, channel).find(isMacro);
}

/**
 * Whether the device already has the channel's sequence, as an earlier import made it: its name
 * and the commands it sends. Another sequence of that name is replaced by the import.
 */
export function hasChannelMacro(
  commands: readonly DeviceCommand[],
  channel: string,
  steps: readonly MacroStep[],
): boolean {
  const found = channelMacro(commands, channel);
  return found !== undefined && stepKey(found.macroSteps) === stepKey(steps);
}

/** Whether the import replaces a sequence of the channel's name that sends other commands. */
export function replacesOtherMacro(
  commands: readonly DeviceCommand[],
  channel: string,
  steps: readonly MacroStep[],
): boolean {
  return (
    channelMacro(commands, channel) !== undefined && !hasChannelMacro(commands, channel, steps)
  );
}

/**
 * The favourite of an imported channel: its label, its icon, the sequence of the device by its id
 * (a renamed sequence, or a command of the same name on another transport, does not change what it
 * sends), as the favourite editor stores it.
 */
export function channelFavorite(
  line: ChannelLine,
  deviceId: string,
  commandId?: string,
): ScreenButton {
  return {
    label: line.label || line.channel,
    deviceId,
    command: channelMacroName(line.channel),
    ...(commandId && { commandId }),
    transport: 'macro',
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

/** A name as the icon match compares it: letters and digits of any script, lower case, no accents. */
export function iconKey(text: string): string {
  return text
    .normalize('NFKD')
    .replace(/[̀-ͯ]/g, '')
    .toLowerCase()
    .replace(/&/g, 'and')
    .replace(/\+/g, 'plus')
    .replace(/[^\p{L}\p{N}]/gu, '');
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
