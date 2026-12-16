import { describe, expect, it } from 'vitest';
import { readDevice } from '../../../lib/services/harmony-archive';
import { archiveDeviceFixture } from '../../../test/fixtures/harmonyArchive';
import { importFields } from './add-command';
import { archiveCode, isPowerCommand, named, suggest } from './archive';

const makers = [
  { name: 'Sonic Blue', slug: 'Sonic_Blue', count: 3 },
  { name: 'Sony', slug: 'Sony', count: 2450 },
  { name: 'Hisonyx', slug: 'Hisonyx', count: 1 },
];

describe('archive helpers', () => {
  it('suggests names that start with the text, then those that hold it', () => {
    expect(suggest(makers, 'SON', ({ name }) => name).map(({ name }) => name)).toEqual([
      'Sonic Blue',
      'Sony',
      'Hisonyx',
    ]);
    expect(suggest(makers, 'ony', ({ name }) => name).map(({ name }) => name)).toEqual([
      'Sony',
      'Hisonyx',
    ]);
    const many = Array.from({ length: 80 }, (_, n) => `M${n}`);
    expect(suggest(many, '', (name) => name)).toHaveLength(50);
  });

  it('finds the manufacturer named exactly, case aside', () => {
    expect(named(makers, ' sony ')).toBe(makers[1]);
    expect(named(makers, 'Son')).toBeUndefined();
  });

  it('marks the power commands, shows a protocol as what a code is, and saves it by its code', () => {
    const device = readDevice(archiveDeviceFixture)!;
    expect(isPowerCommand(device, { name: 'PowerOff' })).toBe(true);
    expect(isPowerCommand(device, { name: 'Mute' })).toBe(false);
    const mute = archiveCode({ name: 'Mute', code: 'G:NEC1:(1)()():3', protocol: 'NEC1' });
    expect(mute).toEqual({ name: 'Mute', code: 'G:NEC1:(1)()():3', detail: 'NEC1' });
    expect(archiveCode({ name: 'Mute', code: '0000 006D' })).toEqual({
      name: 'Mute',
      code: '0000 006D',
    });
    expect(importFields(mute)).toEqual({ name: 'Mute', raw: 'G:NEC1:(1)()():3' });
  });
});
