/**
 * Infrared codes of other formats turned into codes the Hub sends (docs/API.md 5.1): a Harmony
 * raw code (`F<carrier>P<mark>S<space>…`, hexadecimal) or a `G:` keycode. Ported from the legacy
 * client (android-app/src/irdb.js); every function answers '' for what it cannot turn.
 */

/** The most timings a raw code holds (payload/source/ir_encoder.h, `IR_RAW_MAX_TIMINGS`). */
export const RAW_MAX_TIMINGS = 2048;
/** The longest code the Hub sends, in microseconds (ir_encoder.c, `IR_MAX_SEQUENCE_US`). */
const SEQUENCE_MAX_US = 9_500_000;
/** The gap put after a code that ends with a mark, in microseconds. */
export const END_GAP_US = 100_000;

const hex = (value: number) => value.toString(16).toUpperCase();

/**
 * Marks and spaces in microseconds, from a mark, as a Harmony raw code: the carrier is clamped to
 * 10 to 60 kHz, each timing to 1 µs to 0xFFFFF, and a code that ends with a mark gets the end gap.
 * Fewer than two marks give none.
 */
export function rawFromTimings(carrierHz: number, timings: readonly number[]): string {
  const carrier = Math.max(10_000, Math.min(60_000, Math.round(carrierHz || 38_000)));
  const values = timings.map((each) =>
    Math.max(1, Math.min(0xfffff, Math.round(Math.abs(each || 0)))),
  );
  if (values.length % 2) values.push(END_GAP_US);
  if (values.length < 4 || values.length > RAW_MAX_TIMINGS) return '';
  return `F${hex(carrier)}${values.map((each, n) => `${n % 2 ? 'S' : 'P'}${hex(each)}`).join('')}`;
}

/**
 * Signed microseconds (+ mark, - space) as a raw code at 38 kHz: neighbours of one sign are one
 * mark or one space, and a leading space is dropped. Without a negative value, the timings are
 * marks and spaces by position.
 */
export function rawFromSignedTimings(values: readonly number[]): string {
  const signed = values.some((each) => each < 0);
  const merged: number[] = [];
  for (const value of values) {
    if (!value || !Number.isFinite(value)) continue;
    const last = merged.length - 1;
    if (signed && last >= 0 && value > 0 === merged[last] > 0) merged[last] += value;
    else merged.push(value);
  }
  while (merged.length > 0 && merged[0] < 0) merged.shift();
  return rawFromTimings(38_000, merged);
}

/** A Pronto hex code (learned, `0000`) as a raw code. */
export function rawFromPronto(pronto: string): string {
  const words = pronto
    .trim()
    .split(/\s+/)
    .map((word) => (/^[0-9a-f]{4}$/i.test(word) ? parseInt(word, 16) : NaN));
  if (words.length < 8 || words.some((word) => Number.isNaN(word)) || words[0] !== 0) return '';
  const unit = (words[1] || 1) * 0.241246;
  const pairs = words[2] + words[3];
  const timings = words.slice(4, 4 + pairs * 2).map((word) => word * unit);
  return rawFromTimings(1_000_000 / unit, timings);
}

/** The timings of a raw code, and its carrier. */
function rawTimings(raw: string): { carrier: number; timings: number[] } {
  const carrier = parseInt(/^F([0-9A-F]+)/i.exec(raw)?.[1] ?? '', 16);
  const timings = (raw.match(/[PS][0-9A-F]+/gi) ?? []).map((part) => parseInt(part.slice(1), 16));
  return { carrier, timings };
}

/**
 * Whether the Hub refuses a raw or Pronto code for its length: too many timings, or a part (a
 * Pronto code's first or repeated one) that lasts too long. Never for a keycode.
 */
export function isTooLong(code: string): boolean {
  const over = (timings: readonly number[]) =>
    timings.reduce((sum, each) => sum + each, 0) > SEQUENCE_MAX_US;
  if (/^F/i.test(code)) {
    const { timings } = rawTimings(code);
    return timings.length > RAW_MAX_TIMINGS || over(timings);
  }
  if (!/^0000 /.test(code)) return false;
  const [, unit, once, repeat, ...cycles] = code.split(' ').map((word) => parseInt(word, 16));
  const timings = cycles.map((each) => each * (unit || 109) * 0.241246);
  return over(timings.slice(0, once * 2)) || over(timings.slice(once * 2, (once + repeat) * 2));
}

/**
 * Whether a frame is Sony SIRC: a header of about 2.4 ms and 0.6 ms, then 12, 15 or 20 bits, so
 * 13, 16 or 21 marks in all. Counted in the frame, since files split the bits differently
 * (`bits 11` and a `ptrail`, or `post_data_bits`).
 */
export function isSony(frame: readonly number[]): boolean {
  const [mark = 0, space = 0] = frame;
  const marks = Math.ceil(frame.length / 2);
  return (
    Math.abs(mark - 2400) <= 300 && Math.abs(space - 600) <= 200 && [13, 16, 21].includes(marks)
  );
}

/**
 * Whether a press sends an infrared code once whatever the device's repeats, as it has no repeat
 * part (docs/API.md 5.1, "Frames of a press"): a learned code, a keycode with its start group
 * alone, or a Pronto code with a once sequence alone. The Hub sends a Sony one three times.
 */
export function sentOnce(code: string): boolean {
  if (/^F/i.test(code)) return true;
  if (code.startsWith('G:')) {
    return /^G:(?![^:]*Sony)[^:]*:\([^)]+\)(?:\(\))+(?::|$)/.test(code);
  }
  return (
    /^0000 [0-9a-f]{4} (?!0000)[0-9a-f]{4} 0000 /i.test(code) &&
    !isSony(rawTimings(rawFromPronto(code)).timings)
  );
}

/** The shortest space that ends a frame, in microseconds (docs/API.md 5.2a). */
const FRAME_GAP_US = 20_000;

/**
 * A Pronto code that is sent once with its once sequence as its repeat sequence, so a press sends
 * the device's repeats; '' for any other code, and for one without a gap at its end, whose frames
 * would run into one another.
 */
export function repeatingPronto(code: string): string {
  const gap = rawTimings(rawFromPronto(code)).timings.at(-1) ?? 0;
  if (!sentOnce(code) || gap < FRAME_GAP_US) return '';
  return code.replace(/^(\S+ \S+) (\S+) (\S+)/, '$1 $3 $2');
}

/** Raw codes sent one after the other as one code, at the first one's carrier. */
export function joinRaw(raws: readonly string[]): string {
  if (raws.length === 0 || raws.some((raw) => raw === '')) return '';
  // A raw code made here always ends with a space: they follow one another as they are.
  const timings = raws.flatMap((raw) => rawTimings(raw).timings);
  return rawFromTimings(rawTimings(raws[0]).carrier, timings);
}

/**
 * A Broadlink IR packet in Base64 (SmartIR): 0x26, a repeat, a little-endian length, then each
 * timing as one byte, or 0 and two bytes big-endian, in units of 8192/269 µs; 38 kHz assumed. It
 * reads what Python's `b64decode` takes: other characters are left out, padding added.
 */
export function rawFromBroadlink(base64: string): string {
  let clean = base64.replace(/[^A-Za-z0-9+/]/g, '');
  if (clean.length % 4 === 1) clean = clean.slice(0, -1);
  if (clean === '') return '';
  clean += '==='.slice((clean.length + 3) % 4);
  let bytes: Uint8Array;
  try {
    bytes = Uint8Array.from(atob(clean), (char) => char.charCodeAt(0));
  } catch {
    return '';
  }
  if (bytes.length < 4 || bytes[0] !== 0x26) return '';
  const length = bytes[2] | (bytes[3] << 8);
  const end = Math.min(bytes.length, 4 + length);
  const timings: number[] = [];
  let at = 4;
  while (at < end) {
    let value = bytes[at++];
    if (value === 0) {
      if (at + 1 >= end) break;
      value = (bytes[at] << 8) | bytes[at + 1];
      at += 2;
    }
    if (value === 0) {
      // Zeros to the end are padding; a zero inside would swap marks and spaces.
      if (bytes.slice(at, end).every((byte) => byte === 0)) break;
      return '';
    }
    timings.push((value * 8192) / 269);
  }
  return rawFromTimings(38_000, timings);
}

/** A byte with its bits in the other order. */
function reverseBits(byte: number): number {
  let value = ((byte & 0xf0) >> 4) | ((byte & 0x0f) << 4);
  value = ((value & 0xcc) >> 2) | ((value & 0x33) << 2);
  value = ((value & 0xaa) >> 1) | ((value & 0x55) << 1);
  return value & 0xff;
}

const isByte = (value: number) => Number.isInteger(value) && value >= 0 && value <= 255;

/**
 * The header of an NEC-family code: NEC's 9 ms mark and 4.5 ms space, or Samsung's 4.5 ms and
 * 4.5 ms (Samsung32, NECx). The Hub's encoder (ir_encoder.c) sends each with its own keycode.
 */
export type NecHeader = 'nec' | 'samsung';

/**
 * An NEC-family code (device, subdevice, function, and the function's complement unless the code
 * gives another byte) as the Hub's 32-bit keycode for its header, least significant bit first
 * (legacy `keyFromParts`, which gave every one NEC's header).
 */
export function necKeycode(
  header: NecHeader,
  device: number,
  subdevice: number,
  command: number,
  last = ~command & 0xff,
): string {
  if (![device, subdevice, command, last].every(isByte)) return '';
  const value =
    ((reverseBits(device) << 24) |
      (reverseBits(subdevice) << 16) |
      (reverseBits(command) << 8) |
      reverseBits(last)) >>>
    0;
  return necValueKeycode(header, value);
}

/** The keycode of a whole 32-bit NEC-family value, in the order it is sent (first bit highest). */
export function necValueKeycode(header: NecHeader, value: number): string {
  const bits = `0x${hex(value).padStart(8, '0')}`;
  return header === 'samsung'
    ? `G:Samsung 32 Bit:()(${bits})():3`
    : `G:Toshiba 32 Bit:(${bits})(Repeat)():3`;
}
