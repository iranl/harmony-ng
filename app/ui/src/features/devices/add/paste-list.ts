import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import {
  necValueKeycode,
  rawFromBroadlink,
  rawFromSignedTimings,
} from '../../../lib/services/ir-codes';
import {
  cleanName,
  coded,
  parseIrdbCsv,
  uncoded,
  type Coded,
  type IrFileCommand,
} from '../../../lib/services/ir-files';
import { cleanCode, irProtocol } from '../command-codes';
import { nameKey } from '../devices';
import type { ImportCode } from './add-command';
import { communityCode } from './community';
import { necHexKeycode } from './nec';

/** Why a line gives no command, whatever its code: no code, no name, or a name used above. */
type LineProblem = 'no_code' | 'no_name' | 'name_used';

/** A line of a pasted list: its command, or why it has none. */
export interface ListLine extends IrFileCommand {
  /** Its place in the text, from 1. */
  readonly line: number;
  readonly lineProblem?: LineProblem;
}

type Read = Coded & Pick<IrFileCommand, 'protocol'>;

/** A way to write a code at the end of a line, after the name and a separator. */
interface Format {
  readonly code: RegExp;
  readonly read: (code: string, protocol?: string) => Read;
}

/** Protocols people name before a hexadecimal value that the Hub's keycodes here do not hold. */
const HEX_PROTOCOLS = String.raw`nec|samsung|sony|sirc|rc-?[56]|jvc|panasonic|sharp|denon|rca`;

/** Pronto hex: only learned codes (0000) are sent, with every pair of the length they give. */
function readPronto(text: string): Read {
  const words = text.split(/[\s,]+/);
  if (words[0] !== '0000') return { ...uncoded('protocol'), protocol: `Pronto ${words[0]}` };
  const pairs = parseInt(words[2], 16) + parseInt(words[3], 16);
  const whole = pairs > 0 && words.length >= 4 + pairs * 2;
  return coded(whole && irProtocol(words.join(' ')) ? words.join(' ') : '', 'pronto');
}

function readKeycode(code: string): Read {
  if (irProtocol(code) && /^G:[^:]+:./.test(code)) return coded(code, 'keycode');
  const [, protocol] = code.split(':');
  return { ...uncoded(irProtocol(code) ? 'malformed' : 'protocol'), protocol };
}

function readTimings(text: string): Read {
  const timings = text.split(/[\s,]+/).map(Number);
  return coded(rawFromSignedTimings(timings), 'raw', timings.length);
}

/** Eight hexadecimal digits in the order they are sent: NEC, unless the line says Samsung. */
function readHex(hex: string, protocol = 'NEC'): Read {
  if (!/^(nec|samsung)/i.test(protocol)) return { ...uncoded('protocol'), protocol };
  const keycode = necHexKeycode(hex);
  const code =
    keycode && /^samsung/i.test(protocol) ? necValueKeycode('samsung', parseInt(hex, 16)) : keycode;
  return { ...coded(code, 'keycode'), protocol };
}

/** Tried in this order; the code is the last group, a protocol named before it the one between. */
const FORMATS: readonly Format[] = [
  // The other Pronto formats start with 0100, or 5000 to 7000 then a word below 1000.
  {
    code: /(^|[\s,;:=|"'])((?:0000|0100|[5-7]000(?=[\s,]+0))[\s,]+[0-9a-f]{4}(?:[\s,].*)?)$/i,
    read: readPronto,
  },
  { code: /(^|[\s,;:=|"'])(G:.*)$/, read: readKeycode },
  {
    code: /(^|[\s,;:=|"'])(F[0-9a-f]{3,}P.*)$/i,
    read: (code) => coded(irProtocol(code) ? code : '', 'raw'),
  },
  {
    // A Broadlink infrared packet starts with 0x26, `Jg` in Base64.
    code: /(^|[\s,;:=|"'])(?:b64:)?(Jg[A-Za-z0-9+/]{14,}={0,2})$/,
    read: (code) => coded(rawFromBroadlink(code), 'broadlink'),
  },
  {
    // A number of one or two digits is the end of the name ("HDMI 1"), not a timing.
    code: /(^|[\s,;:=|"'[])((?!\d{1,2}[\s,])[+-]?\d+(?:\.\d+)?(?:[\s,]+[+-]?\d+(?:\.\d+)?)+)$/,
    read: readTimings,
  },
  {
    code: new RegExp(
      String.raw`(^|[\s,;:=|"'])(?:((?:${HEX_PROTOCOLS})\w*)[\s,:]+)?(0x[0-9a-f]+|[0-9a-f]{8})$`,
      'i',
    ),
    read: readHex,
  },
];

/** A row of an irdb CSV file: name, protocol, device, subdevice, function. */
const IRDB_ROW = /,\s*[a-z][^,]*,\s*\d+\s*,\s*(?:-?\d+)?\s*,\s*\d+$/i;

function readLine(text: string): Omit<ListLine, 'line'> {
  if (IRDB_ROW.test(text)) {
    const [row] = parseIrdbCsv(text);
    if (row) return row;
  }
  // What closes a quoted or bracketed code, and a comma after it, is not part of it.
  const line = text.replace(/[\s"',;\]]+$/, '');
  for (const { code, read } of FORMATS) {
    const match = code.exec(line);
    if (!match) continue;
    const name = line
      .slice(0, match.index)
      .replace(/^[\s"']+/, '')
      .replace(/[\s"',;:=|[]+$/, '');
    const found = match[match.length - 1];
    return {
      name: cleanName(name),
      ...read(cleanCode(found), match.length > 3 ? match[2] : undefined),
    };
  }
  return { name: '', ...uncoded('malformed'), lineProblem: 'no_code', protocol: excerpt(text) };
}

/** The start of a line that has no code, to find it in the text. */
const excerpt = (text: string) => (text.length > 40 ? `${text.slice(0, 40)}…` : text);

/**
 * The commands of a pasted list, one per line: a name, then its code as people paste it: Pronto
 * hex, a Harmony raw code or `G:` keycode, a Broadlink packet in Base64, timings in microseconds,
 * or an NEC or Samsung value of eight hexadecimal digits; or a row of an irdb CSV file. Empty
 * lines, comments (`# …`, `// …`) and irdb's heading are passed over.
 */
export function readCodeList(text: string): ListLine[] {
  const names = new Set<string>();
  const out: ListLine[] = [];
  text.split(/\r?\n|\r/).forEach((raw, index) => {
    const trimmed = raw.trim();
    if (trimmed === '' || /^(?:#(?:\s|$)|\/\/|functionname,)/i.test(trimmed)) return;
    const read = readLine(trimmed);
    const key = nameKey(read.name);
    const lineProblem =
      read.lineProblem ??
      (key === '' ? 'no_name' : read.code && names.has(key) ? 'name_used' : undefined);
    if (read.code && !lineProblem) names.add(key);
    out.push({
      ...read,
      line: index + 1,
      ...(lineProblem && { ...uncoded('malformed'), lineProblem }),
    });
  });
  return out;
}

const LINE_PROBLEMS: Readonly<Record<LineProblem, MessageKey>> = {
  no_code: 'command_add.paste_why_no_code',
  no_name: 'command_add.paste_why_no_name',
  name_used: 'command_add.paste_why_name_used',
};

/** A line as the import list shows it: one without a command says which line it is, and why. */
export function listCode({ line, lineProblem, ...entry }: ListLine): ImportCode {
  const command = communityCode(entry);
  if (command.code) return command;
  const place = t('command_add.paste_line', { line });
  return {
    ...command,
    name: command.name || place,
    detail: [command.name && place, command.detail].filter(Boolean).join(' · '),
    ...(lineProblem && { problem: t(LINE_PROBLEMS[lineProblem]) }),
  };
}
