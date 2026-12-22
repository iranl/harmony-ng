import { describe, expect, it, vi } from 'vitest';
import {
  archiveCodesetFixture,
  archiveDeviceFixture,
  archiveIndexFixture,
  archiveModelsFixture,
} from '../../test/fixtures/harmonyArchive';
import {
  HarmonyArchive,
  readCodeset,
  readDevice,
  readManufacturers,
  readModels,
} from './harmony-archive';

describe('Harmony archive', () => {
  it('reads manufacturers, dropping a nameless one and a folder that leaves the archive', () => {
    expect(readManufacturers(archiveIndexFixture)).toEqual([
      { name: '1 by one', slug: '1_by_one', count: 7 },
      { name: '1&1', slug: '1_1', count: 4 },
      { name: 'Sony', slug: 'Sony', count: 2450 },
      { name: 'Sonic Blue', slug: 'Sonic_Blue', count: 3 },
    ]);
    expect(readManufacturers({ not: 'a list' })).toEqual([]);
  });

  it('reads models trimmed, without the nameless or a path that leaves the folder', () => {
    expect(readModels(archiveModelsFixture)).toEqual([
      { model: 'BDP-S590', file: 'BDP-S590-231542.json' },
      { model: 'kdl-32bx328', file: 'kdl-32bx328.json' },
    ]);
  });

  it('reads a device’s power, inputs, warm-up and codeset', () => {
    expect(readDevice(archiveDeviceFixture)).toEqual({
      manufacturer: 'Sony',
      model: 'kdl-32bx328',
      deviceType: 1,
      codeset: 'codesets/a0/a02716b93841c0d3.json',
      power: { type: 'discrete', on: ['PowerOn'], off: ['PowerOff'] },
      inputs: ['HDMI 1', 'HDMI 2'],
      powerOnDelayMs: 5000,
    });
    expect(readDevice({ ...archiveDeviceFixture, codeset: '../secret' })).toBeNull();
    expect(readDevice(null)).toBeNull();
  });

  it('takes a command’s Pronto, else its keycode, and drops one with neither', () => {
    expect(readCodeset(archiveCodesetFixture)).toEqual([
      {
        name: 'PowerOn',
        code: archiveCodesetFixture.commands[0].pronto,
        protocol: 'Sony 12 Bit',
      },
      { name: 'PowerOff', code: 'G:Sony 12 Bit:()(0xF50)():3', protocol: 'Sony 12 Bit' },
      {
        name: 'VolumeUp',
        code: archiveCodesetFixture.commands[2].pronto,
        protocol: 'Sony 12 Bit',
      },
    ]);
  });

  it('reads each file from jsDelivr, else from GitHub, once', async () => {
    const download = vi.fn(async (url: string | URL | Request) => {
      const path = String(url);
      if (path.startsWith('https://cdn.jsdelivr.net/')) return new Response('', { status: 503 });
      return Response.json(
        path.endsWith('/main/index.json') ? archiveIndexFixture : archiveModelsFixture,
      );
    });
    const archive = new HarmonyArchive(download as typeof fetch);
    const [sony] = (await archive.manufacturers()).filter(({ slug }) => slug === 'Sony');
    await archive.manufacturers();
    await expect(archive.models(sony)).resolves.toHaveLength(2);

    expect(download.mock.calls.map(([url]) => String(url))).toEqual([
      'https://cdn.jsdelivr.net/gh/pickysysadmin/logitech-harmony-ir-archive@main/index.json',
      'https://raw.githubusercontent.com/pickysysadmin/logitech-harmony-ir-archive/main/index.json',
      'https://cdn.jsdelivr.net/gh/pickysysadmin/logitech-harmony-ir-archive@main/devices/Sony/index.json',
      'https://raw.githubusercontent.com/pickysysadmin/logitech-harmony-ir-archive/main/devices/Sony/index.json',
    ]);
  });

  it('says so for a model without a codeset, and reads a failed file again next time', async () => {
    let fail = true;
    const download = vi.fn(async () => {
      if (fail) throw new TypeError('offline');
      return Response.json({ codeset: '' });
    });
    const archive = new HarmonyArchive(download as typeof fetch);
    const sony = { name: 'Sony', slug: 'Sony', count: 1 };
    const model = { model: 'X', file: 'x.json' };
    await expect(archive.device(sony, model)).rejects.toThrow('offline');
    fail = false;
    await expect(archive.device(sony, model)).rejects.toThrow('no codeset');
  });
});
