import { it, expect } from 'vitest';
import { compactNec, necHex } from './nec';
it('reads the first full frame in the order the Hub sends NEC', () => {
  const raw =
    'F9470P2328S1194' +
    Array.from(
      '00100000110111110001000011101111',
      (b) => 'P230S' + (b === '1' ? '69A' : '230'),
    ).join('') +
    'P230S9C40';
  expect(necHex(raw)).toBe('20DF10EF');
  expect(necHex(raw.slice(0, 90))).toBe('');
  expect(compactNec('0x20df10ef')).toBe('G:NEC1:()(0x20DF10EF)():3');
  expect(compactNec('123')).toBe('');
});
