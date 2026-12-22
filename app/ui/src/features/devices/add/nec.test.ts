import { describe, expect, it } from 'vitest';
import { necKeycode } from '../../../lib/services/ir-codes';
import { necHex, necHexKeycode } from './nec';

const BITS = '00100000110111110001000011101111';
/** A learned NEC frame: header, 32 bits, stop mark and the gap after it. */
function press({
  mark = 9000,
  space = 4500,
  stop = 560,
  bit = {} as Record<number, number[]>,
} = {}) {
  const pulses = [
    [mark, space],
    ...[...BITS].map((b, i) => bit[i] ?? [560, b === '1' ? 1690 : 560]),
  ];
  const hex = (us: number) => Math.round(us).toString(16).toUpperCase();
  return `F9470${pulses.map(([on, off]) => `P${hex(on)}S${hex(off)}`).join('')}P${hex(stop)}S9C40`;
}

describe('necHex', () => {
  it('reads the first whole frame in the order the Hub sends NEC', () => {
    expect(necHex(press())).toBe('20DF10EF');
    expect(necHex(press().slice(0, 90))).toBe('');
  });

  it('takes lengths up to 25 % off, and no more', () => {
    expect(necHex(press({ mark: 9000 * 1.24 }))).toBe('20DF10EF');
    expect(necHex(press({ mark: 9000 * 1.26 }))).toBe('');
    expect(necHex(press({ bit: { 2: [560, 1690 * 1.24] } }))).toBe('20DF10EF');
    expect(necHex(press({ bit: { 2: [560, 1690 * 1.26] } }))).toBe('');
  });

  it('refuses another header, a wrong stop mark and a bit of another length', () => {
    expect(necHex(press({ mark: 4500 }))).toBe('');
    expect(necHex(press({ space: 2250 }))).toBe('');
    expect(necHex(press({ stop: 1690 }))).toBe('');
    expect(necHex(press({ bit: { 5: [1690, 560] } }))).toBe('');
    expect(necHex(press({ bit: { 5: [560, 2500] } }))).toBe('');
    expect(necHex(press({ bit: { 5: [560, 1000] } }))).toBe('');
  });
});

describe('necHexKeycode', () => {
  it('gives the keycode an import of the same code gets', () => {
    expect(necHexKeycode('0x20df10ef')).toBe(necKeycode('nec', 4, 251, 8));
    expect(necHexKeycode(' FFFFFFFF ')).toBe('G:Toshiba 32 Bit:(0xFFFFFFFF)(Repeat)():3');
  });

  it('refuses anything but eight hex digits', () => {
    for (const text of ['', '123', '20DF10EF0', '20DF10EG']) expect(necHexKeycode(text)).toBe('');
  });
});
