import { isRecord } from '../util/guards';
import {
  END_GAP_US,
  isTooLong,
  joinRaw,
  necKeycode,
  type NecHeader,
  RAW_MAX_TIMINGS,
  rawFromBroadlink,
  rawFromPronto,
  rawFromSignedTimings,
  rawFromTimings,
} from './ir-codes';

/**
 * The commands of a community infrared file (Flipper-IRDB `.ir`, probonopd/irdb CSV, LIRC
 * `lircd.conf`, SmartIR JSON), as the legacy client reads them (android-app/src/irdb.js), each
 * with the code the Hub sends (docs/API.md 5.1). Untrusted text: what cannot be read is left out,
 * what the Hub cannot send has no code.
 */
export type IrFileFormat = 'flipper' | 'irdb' | 'lirc' | 'smartir';

/** What a command's code was made from; `unsupported` has none. */
export type IrCodeKind = 'keycode' | 'raw' | 'pronto' | 'broadlink' | 'unsupported';

/**
 * Why a command has no code: a protocol or encoding this reader does not build, a code cut short
 * or not valid, one longer than the Hub sends, or the code of another command of the file.
 */
export type IrProblem = 'protocol' | 'malformed' | 'long' | 'same';

/**
 * A SmartIR climate file's state a code sets (`cool` › `auto` › `16`): its mode, fan speed and
 * swing ('' when the file has none), and its temperature (null for a state without one, such as
 * `fan_only`).
 */
export interface ClimateState {
  readonly mode: string;
  readonly fan: string;
  readonly swing: string;
  readonly temp: number | null;
}

export interface IrFileCommand {
  readonly name: string;
  /** A Harmony raw code, a `G:` keycode or Pronto hex; '' when the Hub cannot send it. */
  readonly code: string;
  readonly kind: IrCodeKind;
  /** Why it has no code. */
  readonly problem?: IrProblem;
  /** The command whose code it repeats (`same`). */
  readonly sameAs?: string;
  /** The file's own name of its protocol or encoding, when it gives one. */
  readonly protocol?: string;
  /**
   * The states of a SmartIR air conditioner a code sets: its own, and those of the codes with the
   * same code that `uniqueCommands` skipped. None for a code that sets no state (Off).
   */
  readonly climates?: readonly ClimateState[];
}

/** The longest command name kept (legacy `safeImportName`). */
const NAME_MAX = 96;

/** A name the Hub stores as it is: no `|`, quote, backslash or line break, one space at most. */
export function cleanName(name: string): string {
  return name
    .replace(/[|"\\\r\n]/g, ' ')
    .replace(/\s+/g, ' ')
    .trim()
    .slice(0, NAME_MAX);
}

/** A code and what it was made from; none at all is `unsupported`. */
export type Coded = Pick<IrFileCommand, 'code' | 'kind' | 'problem'>;

export const uncoded = (problem: IrProblem): Coded => ({ code: '', kind: 'unsupported', problem });

/** A code, unless there is none or the Hub refuses it: made of `timings` values, if known. */
export function coded(code: string, kind: Exclude<IrCodeKind, 'unsupported'>, timings = 0): Coded {
  if (code ? isTooLong(code) : timings > RAW_MAX_TIMINGS) return uncoded('long');
  return code ? { code, kind } : uncoded('malformed');
}

function command(name: string, code: Coded, protocol?: string): IrFileCommand {
  return { name, ...code, ...(protocol && { protocol }) };
}

/** Marks and spaces as a raw code. */
const rawCoded = (carrier: number, timings: readonly number[]): Coded =>
  coded(rawFromTimings(carrier, timings), 'raw', timings.length);

const lines = (text: string) => text.replace(/\r/g, '').split('\n');
const numbers = (text: string) =>
  text
    .trim()
    .split(/[\s,]+/)
    .filter((each) => each !== '')
    .map(Number);
const hexBytes = (text: string) =>
  text
    .trim()
    .split(/\s+/)
    .map((each) => parseInt(each, 16));

/** A Flipper `parsed` signal of the NEC family as a keycode; none for another protocol. */
function flipperKeycode(protocol: string, address: number[], code: number[]): Coded {
  const [device, second] = address;
  const [command, last] = code;
  switch (protocol) {
    case 'NEC':
    case 'Pioneer':
      return coded(necKeycode('nec', device, ~device & 0xff, command), 'keycode');
    case 'NECext':
      // Both command bytes as the file gives them; a second byte of 00 is most often one a
      // conversion left out (Flipper-IRDB's `_Converted_` folder): the complement then.
      return coded(necKeycode('nec', device, second, command, last || undefined), 'keycode');
    case 'Samsung32':
      return coded(necKeycode('samsung', device, device, command), 'keycode');
    default:
      return uncoded('protocol');
  }
}

/** A Flipper Zero `.ir` file: `name:`, `type:` and the fields of each signal, `#` between them. */
export function parseFlipper(text: string): IrFileCommand[] {
  const out: IrFileCommand[] = [];
  let fields: Record<string, string> = {};
  const push = () => {
    const name = cleanName(fields['name'] ?? '');
    const type = (fields['type'] ?? '').toLowerCase();
    if (name && type === 'parsed') {
      const protocol = fields['protocol'] ?? '';
      const code = flipperKeycode(
        protocol,
        hexBytes(fields['address'] ?? ''),
        hexBytes(fields['command'] ?? ''),
      );
      out.push(command(name, code, protocol));
    } else if (name && type === 'raw') {
      const carrier = Number(fields['frequency']) || 38_000;
      out.push(command(name, rawCoded(carrier, numbers(fields['data'] ?? ''))));
    }
    fields = {};
  };
  for (const raw of lines(text)) {
    const line = raw.trim();
    if (line.startsWith('#')) {
      push();
      continue;
    }
    const colon = line.indexOf(':');
    if (colon < 0) continue;
    const key = line.slice(0, colon).trim().toLowerCase();
    const value = line.slice(colon + 1).trim();
    if (key === 'name' && fields['name'] !== undefined) push();
    fields[key] = key === 'data' && fields[key] ? `${fields[key]} ${value}` : value;
  }
  push();
  return out;
}

/** The cells of a CSV line, quotes and doubled quotes read. */
function csvCells(line: string): string[] {
  const cells: string[] = [];
  let cell = '';
  let quoted = false;
  for (let at = 0; at < line.length; at++) {
    const char = line[at];
    if (char === '"' && quoted && line[at + 1] === '"') {
      cell += '"';
      at++;
    } else if (char === '"') quoted = !quoted;
    else if (char === ',' && !quoted) {
      cells.push(cell);
      cell = '';
    } else cell += char;
  }
  return [...cells, cell].map((each) => each.trim());
}

/**
 * The irdb protocols sent as NEC-family keycodes: NEC1, NEC2 and Pioneer with NEC's header and the
 * device's complement as default subdevice; NECx1, NECx2 and Samsung32 with Samsung's header and
 * the device itself. The `-f16` variants have a 16-bit function, which no keycode here holds.
 */
function irdbHeader(protocol: string): { header: NecHeader; complement: boolean } | null {
  if (/-f16$/i.test(protocol)) return null;
  if (/^(NECx[12]|Samsung32)$/i.test(protocol)) return { header: 'samsung', complement: false };
  if (/^(NEC[12]?|Pioneer)$/i.test(protocol)) return { header: 'nec', complement: true };
  return null;
}

/**
 * A probonopd/irdb CSV file: `functionname,protocol,device,subdevice,function`. An NEC-family
 * protocol becomes a keycode (`irdbHeader`), its default subdevice used when empty or -1.
 */
export function parseIrdbCsv(text: string): IrFileCommand[] {
  return lines(text)
    .map((line) => csvCells(line.trim()))
    .filter(([name = '']) => name !== '' && name !== 'functionname')
    .map(([name, protocol = '', device = '', subdevice = '', fn = '']) => {
      const label = cleanName(name);
      const family = irdbHeader(protocol);
      if (!family) return command(label, uncoded('protocol'), protocol);
      const d = Number(device);
      const fallback = family.complement ? ~d & 0xff : d;
      const s = subdevice === '' || subdevice === '-1' ? fallback : Number(subdevice);
      const code = necKeycode(family.header, d, /^Samsung32$/i.test(protocol) ? d : s, Number(fn));
      return command(label, coded(code, 'keycode'), protocol);
    })
    .filter(({ name }) => name !== '');
}

/** The settings of a LIRC remote that make its codes into timings. */
interface LircRemote {
  readonly flags: string[];
  readonly params: Record<string, number[]>;
}

/** Marks and spaces built one after the other: two of a kind in a row are one. */
class Timings {
  readonly values: number[] = [];

  mark(us: number): void {
    this.add(us, 0);
  }

  space(us: number): void {
    this.add(us, 1);
  }

  get total(): number {
    return this.values.reduce((sum, each) => sum + each, 0);
  }

  private add(us: number, parity: number): void {
    if (!(us > 0)) return;
    if (this.values.length % 2 === parity) this.values.push(us);
    else if (this.values.length > 0) this.values[this.values.length - 1] += us;
  }
}

/** A space-encoded LIRC code (most remotes) as timings: header, bits, trailing mark and gap. */
function lircSpaceTimings({ flags, params }: LircRemote, value: bigint): number[] {
  const [one, zero] = [params['one'], params['zero']];
  if (!one || !zero) return [];
  const timings = new Timings();
  const [headerMark = 0, headerSpace = 0] = params['header'] ?? [];
  timings.mark(headerMark);
  timings.space(headerSpace);
  const reverse = flags.includes('REVERSE');
  const field = (bits: number, data: bigint) => {
    for (let n = 0; n < bits; n++) {
      const bit = reverse ? n : bits - 1 - n;
      const [mark, space] = (data >> BigInt(bit)) & 1n ? one : zero;
      timings.mark(mark);
      timings.space(space);
    }
  };
  const bits = (name: string) => params[name]?.[0] ?? 0;
  const data = (name: string) => BigInt(params[name]?.[0] ?? 0);
  field(bits('pre_data_bits'), data('pre_data'));
  field(bits('bits'), value);
  field(bits('post_data_bits'), data('post_data'));
  timings.mark(params['ptrail']?.[0] ?? 0);
  const gap = params['gap']?.[0] ?? 0;
  if (gap > 0)
    timings.space(flags.includes('CONST_LENGTH') ? Math.max(gap - timings.total, 1) : gap);
  // A frame ends with a space, so the next one starts with its mark.
  timings.space(timings.values.length % 2 ? END_GAP_US : 0);
  return timings.values;
}

/** A LIRC setting's values: decimal, or hexadecimal with `0x`. */
function lircNumbers(values: readonly string[]): number[] {
  return values.map((each) => Number(each)).filter((each) => Number.isFinite(each));
}

/**
 * A LIRC configuration (`lircd.conf`): each remote's codes. A space-encoded remote's codes and
 * raw codes become raw codes; another encoding (RC5, RC6, shift) cannot be sent.
 */
export function parseLirc(text: string): IrFileCommand[] {
  const out: IrFileCommand[] = [];
  let remote: { flags: string[]; params: Record<string, number[]> } | null = null;
  let section: 'codes' | 'raw' | null = null;
  let rawName = '';
  let rawValues: number[] = [];
  const pushRaw = () => {
    if (remote && rawName) {
      const carrier = remote.params['frequency']?.[0] || 38_000;
      out.push(command(rawName, rawCoded(carrier, rawValues), 'LIRC raw'));
    }
    rawName = '';
    rawValues = [];
  };
  for (const raw of lines(text)) {
    const line = raw.replace(/#.*$/, '').trim();
    if (line === '') continue;
    const [word = '', ...rest] = line.split(/\s+/);
    const lower = line.toLowerCase();
    if (lower === 'begin remote') remote = { flags: [], params: {} };
    else if (lower === 'end remote') remote = null;
    else if (!remote) continue;
    else if (lower === 'begin codes') section = 'codes';
    else if (lower === 'begin raw_codes') section = 'raw';
    else if (lower === 'end codes') section = null;
    else if (lower === 'end raw_codes') {
      pushRaw();
      section = null;
    } else if (section === 'raw' && word.toLowerCase() === 'name') {
      pushRaw();
      rawName = cleanName(rest.join(' '));
    } else if (section === 'raw') rawValues.push(...lircNumbers([word, ...rest]));
    else if (section === 'codes') out.push(lircCode(remote, word, rest[0] ?? ''));
    else if (word.toLowerCase() === 'flags')
      remote.flags = rest.join('').toUpperCase().split('|').filter(Boolean);
    else remote.params[word.toLowerCase()] = lircNumbers(rest);
  }
  return out.filter(({ name }) => name !== '');
}

/** Settings this reader does not build: a code that needs one (above 0) cannot be sent. */
const LIRC_UNREAD = ['plead', 'pre', 'post', 'foot'];

/**
 * Whether a frame is Sony SIRC: a header of about 2.4 ms and 0.6 ms, then 12, 15 or 20 bits, so
 * 13, 16 or 21 marks in all. Counted in the frame, since files split the bits differently
 * (`bits 11` and a `ptrail`, or `post_data_bits`).
 */
function isSony(frame: readonly number[]): boolean {
  const [mark = 0, space = 0] = frame;
  const marks = Math.ceil(frame.length / 2);
  return (
    Math.abs(mark - 2400) <= 300 && Math.abs(space - 600) <= 200 && [13, 16, 21].includes(marks)
  );
}

/**
 * How many frames a tap sends: the Hub sends a raw code once (docs/API.md 5.1), so it holds the
 * remote's `min_repeat` repeats, and three frames at least for Sony, whose receivers act only on a
 * repeated frame. A remote with its own short `repeat` signal (NEC's) repeats with that, not the
 * whole code, which a device could take for a second press: one frame then.
 */
function lircFrames({ params }: LircRemote, frame: readonly number[]): number {
  if (params['repeat']?.some((value) => value > 0)) return 1;
  const frames = (params['min_repeat']?.[0] ?? 0) + 1;
  return Math.max(frames, isSony(frame) ? 3 : 1);
}

/** One line of a remote's `codes`: its name and its value, as the remote's encoding sends it. */
function lircCode(remote: LircRemote, name: string, value: string): IrFileCommand {
  const label = cleanName(name);
  const encoding = remote.flags.filter((flag) => !['CONST_LENGTH', 'REVERSE'].includes(flag));
  const spaceEncoded =
    encoding.length === 0 ? remote.params['one'] !== undefined : encoding.includes('SPACE_ENC');
  const unread = LIRC_UNREAD.filter((setting) =>
    remote.params[setting]?.some((value) => value > 0),
  );
  const protocol = [...encoding, ...unread].join('|') || 'LIRC';
  if (!spaceEncoded || unread.length > 0) return command(label, uncoded('protocol'), protocol);
  if (!/^(0x)?[0-9a-f]+$/i.test(value)) return command(label, uncoded('malformed'), protocol);
  const bits = BigInt(value.toLowerCase().startsWith('0x') ? value : `0x${value}`);
  const frame = lircSpaceTimings(remote, bits);
  const timings = Array.from({ length: lircFrames(remote, frame) }, () => frame).flat();
  const carrier = remote.params['frequency']?.[0] || 38_000;
  return command(label, rawCoded(carrier, timings), 'LIRC');
}

/** A Harmony code a SmartIR file may hold as it is: a keycode or a raw code. */
const HARMONY_CODE = /^(G:|F[0-9A-F]+[PS])/i;

/** A SmartIR state key as a word of a name: `fan_only` gives `Fan only`. */
const word = (key: string) => {
  const spaced = key.replace(/_/g, ' ');
  return spaced.charAt(0).toUpperCase() + spaced.slice(1);
};

/**
 * A SmartIR JSON file: its `commands`, nested by state (`cool` › `auto` › `16` gives the name
 * `Cool Auto 16`), in the file's `commandsEncoding`: Base64 (Broadlink), Pronto or Raw (signed
 * microseconds). A list of codes is sent as one. Another controller's codes cannot be sent.
 */
export function parseSmartIr(text: string): IrFileCommand[] {
  let file: unknown;
  try {
    file = JSON.parse(text);
  } catch {
    return [];
  }
  const commands = isRecord(file) ? file['commands'] : null;
  if (!isRecord(commands) || Array.isArray(commands) || !isRecord(file)) return [];
  const encoding = typeof file['commandsEncoding'] === 'string' ? file['commandsEncoding'] : '';
  const controller =
    typeof file['supportedController'] === 'string' ? file['supportedController'] : '';
  const known = ['base64', 'pronto', 'raw'].includes(encoding.toLowerCase());
  const other = encoding && !known ? `${controller} ${encoding}`.trim() : '';

  /** One code as raw timings, Pronto or a Harmony code; '' when it cannot be sent. */
  const decode = (value: unknown): Coded => {
    const timings = Array.isArray(value)
      ? value
      : encoding.toLowerCase() === 'raw' && typeof value === 'string'
        ? numbers(value.replace(/[[\]]/g, ' '))
        : null;
    if (timings?.every((each) => typeof each === 'number' && Number.isFinite(each))) {
      return coded(rawFromSignedTimings(timings), 'raw', timings.length);
    }
    if (typeof value !== 'string' || other) return uncoded(other ? 'protocol' : 'malformed');
    const code = value.trim();
    if (HARMONY_CODE.test(code)) return coded(code, 'keycode');
    if (rawFromPronto(code)) return coded(code.replace(/\s+/g, ' '), 'pronto');
    const raw = rawFromBroadlink(code);
    // Text that is no Broadlink packet, for another controller, is in that one's own encoding.
    return raw || !controller || /broadlink/i.test(controller)
      ? coded(raw, 'broadlink')
      : uncoded('protocol');
  };

  // A climate file (it lists `operationModes`): each nested code is a state of the unit.
  const climate = Array.isArray(file['operationModes']);
  const out: IrFileCommand[] = [];
  const walk = (node: Record<string, unknown>, prefix: string, path: readonly string[]) => {
    for (const [key, value] of Object.entries(node)) {
      if (/^[_$]/.test(key)) continue;
      const name = prefix ? `${prefix} ${word(key)}` : word(key);
      if (isRecord(value) && !Array.isArray(value)) {
        walk(value, name, [...path, key]);
        continue;
      }
      const codes = Array.isArray(value) && value.every((each) => typeof each === 'string');
      const decoded = codes
        ? joined(value.map(decode))
        : typeof value === 'string' || Array.isArray(value)
          ? decode(value)
          : null;
      if (!decoded) continue;
      const protocol = other || (decoded.kind === 'unsupported' ? controller : undefined);
      const state = climate && path.length > 0 ? climateState([...path, key]) : null;
      out.push({
        name: cleanName(name),
        ...decoded,
        ...(protocol && { protocol }),
        ...(state && { climates: [state] }),
      });
    }
  };
  walk(commands, '', []);
  return out.filter(({ name }) => name !== '');
}

/**
 * The state a climate file's keys name (legacy `climateState`): the mode first, a number last is
 * the temperature, the keys between are the fan speed and the swing.
 */
function climateState(path: readonly string[]): ClimateState {
  const last = path[path.length - 1];
  const temp = /^\d+(\.\d+)?$/.test(last) ? Number(last) : null;
  const [fan = '', swing = ''] = path.slice(1, temp === null ? undefined : -1);
  return { mode: path[0], fan, swing, temp };
}

/** Codes sent one after the other, as one raw code; none when one of them cannot be sent. */
function joined(parts: readonly Coded[]): Coded {
  const raws = parts.map(({ code, kind }) => (kind === 'pronto' ? rawFromPronto(code) : code));
  const failed = parts.find(({ problem }) => problem);
  if (failed) return failed;
  const [first] = parts;
  if (!first || first.kind === 'unsupported' || !raws.every((raw) => /^F/i.test(raw))) {
    return uncoded('malformed');
  }
  const timings = raws.reduce((sum, raw) => sum + (raw.match(/[PS]/gi) ?? []).length, 0);
  return coded(joinRaw(raws), first.kind, timings);
}

/**
 * Every command, with one code each: one that repeats a code is skipped (`same`). The names of
 * those with a code are made unique with a number, as the Hub keeps one command of a name.
 */
export function uniqueCommands(commands: readonly IrFileCommand[]): IrFileCommand[] {
  const kept = new Map<string, number>();
  const names = new Set<string>();
  const out: IrFileCommand[] = [];
  for (const entry of commands) {
    if (!entry.code) {
      out.push(entry);
      continue;
    }
    const key = entry.code.toLowerCase();
    const at = kept.get(key);
    if (at !== undefined) {
      // A state with the code of a kept state joins its states, so the picker still finds it; a
      // code that sets no state (Off) stays one.
      const { climates } = out[at];
      if (climates && entry.climates) {
        out[at] = { ...out[at], climates: [...climates, ...entry.climates] };
      }
      out.push({
        ...command(entry.name, uncoded('same'), entry.protocol),
        sameAs: out[at].name,
      });
      continue;
    }
    kept.set(key, out.length);
    let name = entry.name;
    for (let n = 2; names.has(name.toLowerCase()); n++) name = `${entry.name} ${n}`;
    names.add(name.toLowerCase());
    out.push({ ...entry, name });
  }
  return out;
}

const PARSERS: Readonly<Record<IrFileFormat, (text: string) => IrFileCommand[]>> = {
  flipper: parseFlipper,
  irdb: parseIrdbCsv,
  lirc: parseLirc,
  smartir: parseSmartIr,
};

/** The commands of a file of that format, each code once (`uniqueCommands`). */
export function parseIrFile(format: IrFileFormat, text: string): IrFileCommand[] {
  return uniqueCommands(PARSERS[format](text));
}
