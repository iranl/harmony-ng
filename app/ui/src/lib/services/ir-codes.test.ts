import { describe, expect, it } from 'vitest';
import {
  joinRaw,
  necKeycode,
  rawFromBroadlink,
  rawFromPronto,
  rawFromSignedTimings,
  rawFromTimings,
  repeatingPronto,
  sentOnce,
} from './ir-codes';

/** A Pronto code at 38 kHz with a once sequence alone. */
const oncePronto = (...cycles: number[]) =>
  ['0000', '006D', cycles.length / 2, 0, ...cycles]
    .map((word) => (typeof word === 'string' ? word : word.toString(16).padStart(4, '0')))
    .join(' ');

describe('ir codes', () => {
  it('tells the codes a press sends once from those that repeat', () => {
    expect(sentOnce('F9470P2328S1194P230S9C40')).toBe(true);
    expect(sentOnce('G:NEC1:(1)()():3')).toBe(true);
    expect(sentOnce(oncePronto(342, 171, 21, 1500))).toBe(true);

    expect(sentOnce('G:NEC1:()(1)():3')).toBe(false);
    expect(sentOnce('G:Toshiba 32 Bit:(1)(Repeat)():3')).toBe(false);
    expect(sentOnce('0000 006D 0000 0002 0156 00AB 0015 05DC')).toBe(false);
    expect(sentOnce('0000 006D 0001 0001 0156 00AB 0015 05DC')).toBe(false);
    // Sony: three frames whatever the repeats.
    expect(sentOnce('G:Sony 12 Bit:(0x481)()():3')).toBe(false);
    const bits = Array.from({ length: 11 }, () => [23, 23]).flat();
    expect(sentOnce(oncePronto(91, 23, ...bits, 23, 1000))).toBe(false);
  });

  it('makes the once sequence of a Pronto code its repeat sequence', () => {
    expect(repeatingPronto('0000 0068 0002 0000 0156 00AB 0015 05DC')).toBe(
      '0000 0068 0000 0002 0156 00AB 0015 05DC',
    );
    // Without a gap at its end, the frames would run into one another.
    expect(repeatingPronto(oncePronto(342, 171, 21, 21))).toBe('');
    expect(repeatingPronto('0000 0068 0000 0002 0156 00AB 0015 05DC')).toBe('');
    expect(repeatingPronto('G:NEC1:(1)()():3')).toBe('');
    expect(repeatingPronto('F9470P2328S1194P230S9C40')).toBe('');
  });

  it('writes timings as a Harmony raw code, ending with a space', () => {
    expect(rawFromTimings(38_000, [9000, 4500, 560, 560])).toBe('F9470P2328S1194P230S230');
    // A code that ends with a mark gets a 100 ms gap.
    expect(rawFromTimings(38_000, [9000, 4500, 560])).toBe('F9470P2328S1194P230S186A0');
    // The carrier and each timing are clamped; a timing of 0 or not a number counts 1 µs.
    expect(rawFromTimings(5_000, [2_000_000, 0, Number.NaN, 1])).toBe('F2710PFFFFFS1P1S1');
    expect(rawFromTimings(90_000, [1, 1, 1, 1])).toBe('FEA60P1S1P1S1');
    expect(rawFromTimings(38_000, [9000])).toBe('');
    expect(
      rawFromTimings(
        38_000,
        Array.from({ length: 2048 }, () => 500),
      ),
    ).not.toBe('');
    expect(
      rawFromTimings(
        38_000,
        Array.from({ length: 2050 }, () => 500),
      ),
    ).toBe('');
  });

  it('merges signed timings of one sign and drops a leading space', () => {
    expect(rawFromSignedTimings([-1000, 9000, -4000, -500, 560, -560, 560])).toBe(
      rawFromTimings(38_000, [9000, 4500, 560, 560, 560]),
    );
    // Without a negative value the timings are marks and spaces by position.
    expect(rawFromSignedTimings([9000, 4500, 560, 560])).toBe(
      rawFromTimings(38_000, [9000, 4500, 560, 560]),
    );
    expect(rawFromSignedTimings([0, Number.NaN])).toBe('');
  });

  it('turns learned Pronto hex into a raw code, and nothing else', () => {
    // The legacy client's own result for this code.
    expect(rawFromPronto('0000 006D 0002 0000 0157 00AC 0015 0689')).toBe(
      'F948DP233BS11ABP228SABD9',
    );
    expect(rawFromPronto(' 0000  006D 0002 0000\n0157 00AC 0015 0689 ')).toBe(
      'F948DP233BS11ABP228SABD9',
    );
    expect(rawFromPronto('0100 006D 0002 0000 0157 00AC 0015 0689')).toBe('');
    expect(rawFromPronto('0000 006D 0002 0000 0157 00AC 0015')).toBe('');
    expect(rawFromPronto('0000 006D 0002 0000 0157 00AC 0015 06ZZ')).toBe('');
  });

  it('joins raw codes at the first one’s carrier', () => {
    const first = rawFromTimings(38_000, [9000, 4500, 560]);
    const second = rawFromTimings(40_000, [560, 560, 900, 900]);
    expect(joinRaw([first, second])).toBe(
      rawFromTimings(38_000, [9000, 4500, 560, 100_000, 560, 560, 900, 900]),
    );
    expect(joinRaw([first, ''])).toBe('');
    expect(joinRaw([])).toBe('');
  });

  it('reads a Broadlink packet, as Python’s Base64 reader would', () => {
    const packet = 'JgAaAB0dOx4cHhweHR4cHhw8HR0dHhweOzsdAA0FAAAAAAAAAAAAAAAAAAA=';
    // The legacy client's own result for this packet.
    const expected =
      'F9470P373S373P705S392P355S392P355S392P373S392P355S392P355S723P373S373P373S392P355S392P705S705P373S18C7E';
    expect(rawFromBroadlink(packet)).toBe(expected);
    expect(rawFromBroadlink(`${packet.slice(0, 20)}\n${packet.slice(20).replace(/=+$/, '')}`)).toBe(
      expected,
    );
    // Not a Broadlink IR packet (0x26), too short, or a zero timing inside.
    expect(rawFromBroadlink(btoa('\x25\x00\x02\x00\x10\x10'))).toBe('');
    expect(rawFromBroadlink(btoa('\x26\x00'))).toBe('');
    expect(rawFromBroadlink(btoa('\x26\x00\x06\x00\x10\x00\x00\x00\x10\x10'))).toBe('');
    expect(rawFromBroadlink('')).toBe('');
  });

  it('writes an NEC-family code as the Hub’s 32-bit keycode for its header', () => {
    // LG Power (NEC device 4, function 8), with NEC's 9 ms header.
    expect(necKeycode('nec', 4, 251, 8)).toBe('G:Toshiba 32 Bit:(0x20DF10EF)(Repeat)():3');
    // Samsung Power, the same bits with Samsung's 4.5 ms header (ir_encoder.c sends 4500/4500).
    expect(necKeycode('samsung', 7, 7, 0xe6)).toBe('G:Samsung 32 Bit:()(0xE0E06798)():3');
    // A last byte that is not the function's complement, as NECext may give.
    expect(necKeycode('nec', 1, 2, 3, 0x10)).toBe('G:Toshiba 32 Bit:(0x8040C008)(Repeat)():3');
    expect(necKeycode('nec', 256, 0, 0)).toBe('');
    expect(necKeycode('nec', 1, Number.NaN, 0)).toBe('');
    expect(necKeycode('nec', 1, 1, -1)).toBe('');
    expect(necKeycode('nec', 1, 1, 1, 300)).toBe('');
  });
});
