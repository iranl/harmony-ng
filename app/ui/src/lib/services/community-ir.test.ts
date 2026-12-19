import { describe, expect, it, vi } from 'vitest';
import {
  flipperFixture,
  flipperTreeFixture,
  irdbIndexFixture,
  smartIrDocFixture,
} from '../../test/fixtures/communityIr';
import {
  CommunityIr,
  readIrdbIndex,
  readSmartIrDoc,
  readTree,
  searchFiles,
  type CommunityFile,
} from './community-ir';
import { parseIrFile } from './ir-files';

describe('community infrared databases', () => {
  it('lists the files of a GitHub tree with that extension, inside the repository', () => {
    expect(readTree('flipper', flipperTreeFixture, '.ir')).toEqual([
      {
        source: 'flipper',
        path: 'TVs/Samsung/Samsung_BN59-01315J.ir',
        label: 'TVs › Samsung › Samsung_BN59-01315J',
      },
      { source: 'flipper', path: 'TVs/LG/LG_AKB75095307.ir', label: 'TVs › LG › LG_AKB75095307' },
    ]);
    expect(readTree('lirc', { tree: 'no' }, '.conf')).toEqual([]);
    expect(readTree('lirc', null, '.conf')).toEqual([]);
  });

  it('lists irdb’s own index', () => {
    expect(readIrdbIndex(irdbIndexFixture).map(({ path, label }) => [path, label])).toEqual([
      ['LG/TV/4,-1.csv', 'LG › TV › 4,-1'],
      ['Sony/TV/1,-1.csv', 'Sony › TV › 1,-1'],
      ['3M/Video Projector/134,-1.csv', '3M › Video Projector › 134,-1'],
    ]);
  });

  it('lists the code files of a SmartIR page by brand and models, linked ones only', () => {
    expect(readSmartIrDoc(smartIrDocFixture)).toEqual([
      {
        source: 'smartir',
        path: 'codes/climate/1000.json',
        label: 'Toyotomi – AKIRA GAN/GAG-A128 VL (1000)',
      },
      // A code may link another code's file.
      {
        source: 'smartir',
        path: 'codes/climate/1000.json',
        label: 'Toyotomi – AKIRA GAN/GAG A135FW ML, GAN A160 (1001)',
      },
      // A row without its outer bars.
      {
        source: 'smartir',
        path: 'codes/media_player/1003.json',
        label: 'Philips – 32PFS6908/12 (1003)',
      },
      {
        source: 'smartir',
        path: 'codes/climate/1020.json',
        label: 'Panasonic – CS-CE7HKEW (Swing mode) (1020)',
      },
    ]);
  });

  it('finds the files whose label holds every word, the first hundred', () => {
    const files = readTree('flipper', flipperTreeFixture, '.ir');
    expect(searchFiles(files, 'samsung tv').files.map(({ path }) => path)).toEqual([
      'TVs/Samsung/Samsung_BN59-01315J.ir',
    ]);
    expect(searchFiles(files, '  ')).toEqual({ files, total: 2 });
    expect(searchFiles(files, 'lg samsung')).toEqual({ files: [], total: 0 });
    const many: CommunityFile[] = Array.from({ length: 150 }, (_, n) => ({
      source: 'irdb',
      path: `${n}.csv`,
      label: `TV ${n}`,
    }));
    const search = searchFiles(many, 'tv');
    expect(search.files).toHaveLength(100);
    expect(search.total).toBe(150);
  });

  it('reads a database’s files and a file’s commands from the Internet, once each', async () => {
    const download = vi.fn(async (url: string | URL | Request) => {
      const address = String(url);
      if (address.includes('api.github.com')) return Response.json(flipperTreeFixture);
      if (address.endsWith('/Samsung_BN59-01315J.ir')) return new Response(flipperFixture);
      if (address.includes('irdb') && address.endsWith('/index'))
        return new Response(irdbIndexFixture);
      if (address.includes('SmartIR') && address.endsWith('.md'))
        return new Response(smartIrDocFixture);
      return new Response('', { status: 404 });
    });
    const community = new CommunityIr(download as typeof fetch);

    const files = await community.files('flipper');
    expect(download).toHaveBeenCalledWith(
      'https://api.github.com/repos/Lucaslhm/Flipper-IRDB/git/trees/main?recursive=1',
      expect.objectContaining({ cache: 'no-cache' }),
    );
    expect(await community.commands(files[0])).toEqual(parseIrFile('flipper', flipperFixture));
    expect(download).toHaveBeenLastCalledWith(
      'https://cdn.jsdelivr.net/gh/Lucaslhm/Flipper-IRDB@main/TVs/Samsung/Samsung_BN59-01315J.ir',
      expect.anything(),
    );
    await community.files('flipper');
    expect(download).toHaveBeenCalledTimes(2);

    expect(await community.files('irdb')).toHaveLength(3);
    // The four SmartIR pages, one file list.
    expect(await community.files('smartir')).toHaveLength(16);
    // A file that neither mirror has.
    await expect(community.commands(files[1])).rejects.toThrow('HTTP 404');
    await expect(
      community.commands({ source: 'lirc', path: '../x.conf', label: 'x' }),
    ).rejects.toThrow('Not a file of the database');
  });
});
