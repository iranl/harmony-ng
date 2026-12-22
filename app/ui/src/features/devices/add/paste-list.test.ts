import { describe, expect, it } from 'vitest';
import { necKeycode, rawFromBroadlink, rawFromSignedTimings } from '../../../lib/services/ir-codes';
import { lgMutePronto, lgPowerPronto } from '../../../test/fixtures/pastedCodes';
import { listCode, readCodeList } from './paste-list';

const LG_POWER = necKeycode('nec', 4, 251, 8);
const BROADLINK = 'JgAaAB0dOx4cHhweHR4cHhw8HR0dHhweOzsdAA0FAAAAAAAAAAAAAAAAAAA=';
const RAW = 'F9470P2328S1194P230S230';
const codes = (text: string) => readCodeList(text).map(({ name, code }) => [name, code]);
/** The name, detail and reason of each line, as the import list shows them. */
const shown = (text: string) =>
  readCodeList(text)
    .map(listCode)
    .map(({ name, detail, problem }) => [name, detail, problem]);

describe('pasted lists of codes', () => {
  it('reads a name and Pronto hex, whatever stands between them', () => {
    const lines = [
      `Power ${lgPowerPronto}`,
      `Vol +: ${lgPowerPronto}`,
      `HDMI 1\t${lgPowerPronto}`,
      `"Input, next","${lgPowerPronto}",`,
      `Mute = ${lgPowerPronto.toLowerCase()}`,
      `Menu,${lgPowerPronto.replaceAll(' ', ',')}`,
    ];
    expect(codes(lines.join('\r\n'))).toEqual([
      ['Power', lgPowerPronto],
      ['Vol +', lgPowerPronto],
      ['HDMI 1', lgPowerPronto],
      ['Input, next', lgPowerPronto],
      ['Mute', lgPowerPronto.toLowerCase()],
      ['Menu', lgPowerPronto],
    ]);
  });

  it('reads NEC and Samsung values, and rows of an irdb file', () => {
    expect(
      codes(
        [
          'functionname,protocol,device,subdevice,function',
          'POWER,NEC1,4,-1,8',
          'On 0x20DF10EF',
          'Off: 20df10ef',
          'Volume Up NEC 0x20DF10EF',
          'HDMI 2 20101010',
          'TV power, Samsung, 0xE0E040BF',
        ].join('\n'),
      ),
    ).toEqual([
      ['POWER', LG_POWER],
      ['On', LG_POWER],
      ['Off', LG_POWER],
      ['Volume Up', LG_POWER],
      ['HDMI 2', 'G:Toshiba 32 Bit:(0x20101010)(Repeat)():3'],
      ['TV power', necKeycode('samsung', 7, 7, 2)],
    ]);
  });

  it('reads raw codes, keycodes, timings and Broadlink packets', () => {
    const timings = rawFromSignedTimings([9000, -4500, 560, -560]);
    expect(
      codes(
        [
          `Fan ${RAW}`,
          'Menu: G:NEC1:(4)()(8):3',
          'HDMI 1 9000 -4500 560 -560',
          'Eco: [+9000, -4500, 560, -560]',
          'Slow 5000 4500 560 560',
          `Off b64:${BROADLINK}`,
          `Dry ${BROADLINK}`,
        ].join('\n'),
      ),
    ).toEqual([
      ['Fan', RAW],
      ['Menu', 'G:NEC1:(4)()(8):3'],
      ['HDMI 1', timings],
      ['Eco', timings],
      ['Slow', rawFromSignedTimings([5000, 4500, 560, 560])],
      ['Off', rawFromBroadlink(BROADLINK)],
      ['Dry', rawFromBroadlink(BROADLINK)],
    ]);
  });

  it('passes over empty lines and comments, and keeps the numbers of the others', () => {
    const lines = readCodeList(`# LG TV\n\n// keys\n#1 0x20DF10EF\n  \nMute ${lgMutePronto}\n`);
    expect(lines.map(({ line, name }) => [line, name])).toEqual([
      [4, '#1'],
      [6, 'Mute'],
    ]);
    expect(readCodeList(' \n# nothing')).toEqual([]);
  });

  it('says for each line it cannot take which one it is, and why', () => {
    const protocol = 'Unknown protocol: the app cannot turn it into a code for the Hub.';
    const malformed = 'Malformed code: it is cut short or not valid.';
    const long = 'Too long: the Hub sends at most 2048 timings and 9.5 seconds.';
    expect(
      shown(
        [
          'Power 0x20DF10EF',
          'just some words',
          lgPowerPronto,
          'power 0x20DF906F',
          `Cut ${lgPowerPronto.slice(0, 80)}`,
          `Odd ${lgPowerPronto.replace('0157', '01G7')}`,
          'Old 0100 006D 0001 0000 0157 00AC',
          'Rc5 5000 0073 0000 0001 0001 000C',
          'Play Sony 0xA90',
          'SLEEP,Sony12,1,-1,54',
          'Short 0x20DF',
          'Few 9000 -4500',
          'Topic G:MQTT:PowerOn',
          'Bad F9470P23Q',
          `Hold ${Array(1100).fill('560 -560').join(' ')}`,
          `Wait 0000 006D 000A 0000 ${Array(10).fill('0015 FFFF').join(' ')}`,
        ].join('\n'),
      ).slice(1),
    ).toEqual([
      ['Line 2', 'just some words', 'No code the app can read on this line.'],
      ['Line 3', '', 'No name before the code.'],
      ['power', 'Line 4 · NEC', 'Name already used higher in the list.'],
      ['Cut', 'Line 5', malformed],
      ['Odd', 'Line 6', malformed],
      ['Old', 'Line 7 · Pronto 0100', protocol],
      ['Rc5', 'Line 8 · Pronto 5000', protocol],
      ['Play', 'Line 9 · Sony', protocol],
      ['SLEEP', 'Line 10 · Sony12', protocol],
      ['Short', 'Line 11 · NEC', malformed],
      ['Few', 'Line 12', malformed],
      ['Topic', 'Line 13 · MQTT', protocol],
      ['Bad', 'Line 14', malformed],
      ['Hold', 'Line 15', long],
      ['Wait', 'Line 16', long],
    ]);
    expect(shown('x'.repeat(60))[0][1]).toBe(`${'x'.repeat(40)}…`);
  });
});
