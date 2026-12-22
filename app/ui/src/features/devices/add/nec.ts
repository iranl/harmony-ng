import { necValueKeycode } from '../../../lib/services/ir-codes';

/** How far a learned mark or space may be from NEC's own length. */
const TOLERANCE = 0.25;

/**
 * The 32 bits of a learned press as NEC hex, in the order they are sent (first bit highest), or
 * '' when the press does not start with a whole NEC frame.
 */
export function necHex(raw: string): string {
  if (!/^F[0-9a-f]+(?:P[0-9a-f]+S[0-9a-f]+){33}P[0-9a-f]+/i.test(raw)) return '';
  const pulses = raw
    .split(/[PS]/i)
    .slice(1, 68)
    .map((part) => parseInt(part, 16));
  const near = (n: number, want: number) => Math.abs(n - want) <= want * TOLERANCE;
  if (!near(pulses[0], 9000) || !near(pulses[1], 4500) || !near(pulses[66], 560)) return '';
  let bits = 0;
  for (let i = 2; i < 66; i += 2) {
    const space = pulses[i + 1];
    if (!near(pulses[i], 560) || (!near(space, 560) && !near(space, 1690))) return '';
    bits = bits * 2 + Number(space > 1000);
  }
  return bits.toString(16).padStart(8, '0').toUpperCase();
}

/** The Hub's keycode for eight NEC hex digits (with or without 0x), or '' for anything else. */
export function necHexKeycode(hex: string): string {
  const digits = hex.trim().replace(/^0x/i, '');
  return /^[a-f0-9]{8}$/i.test(digits) ? necValueKeycode('nec', parseInt(digits, 16)) : '';
}
