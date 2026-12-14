import { describe, expect, it } from 'vitest';
import { iconArchive, pngBytes, tarFile } from '../../test/fixtures/icon-archive';
import { gunzip, untarIcons } from './icon-archive';

describe('icon archive', () => {
  it('unzips the archive and keeps its PNG files by base name', async () => {
    const files = untarIcons(await gunzip(await iconArchive(['tv.png', 'Apple_TV.PNG'])));

    expect(files.map(({ name }) => name)).toEqual(['tv.png', 'Apple_TV.PNG']);
    expect(files[0].data).toEqual(pngBytes('tv.png'));
  });

  it('reads a file that fills whole blocks and the one after it', () => {
    const big = new Uint8Array(1024).fill(7);
    const files = untarIcons(
      tarFile([
        { name: 'big.png', data: big },
        { name: 'small.png', data: pngBytes('small.png') },
      ]),
    );

    expect(files.map(({ name, data }) => [name, data.length])).toEqual([
      ['big.png', 1024],
      ['small.png', pngBytes('small.png').length],
    ]);
  });

  it('finds nothing in an empty archive', () => {
    expect(untarIcons(tarFile([]))).toEqual([]);
    expect(untarIcons(new Uint8Array(0))).toEqual([]);
  });
});
