/** A tar entry: a file, or a folder when `data` is missing. */
export interface TarEntry {
  name: string;
  data?: Uint8Array;
}

/** A tiny PNG-like payload: the PNG signature, then the file name so each file differs. */
export function pngBytes(name: string): Uint8Array {
  return new Uint8Array([0x89, 0x50, 0x4e, 0x47, ...new TextEncoder().encode(name)]);
}

/** A ustar archive of `entries`, as `icons.tar.gz` holds once unzipped (docs/API.md 1.8). */
export function tarFile(entries: readonly TarEntry[]): Uint8Array<ArrayBuffer> {
  const blocks: Uint8Array[] = [];
  for (const { name, data } of entries) {
    const header = new Uint8Array(512);
    header.set(new TextEncoder().encode(name), 0);
    header.set(
      new TextEncoder().encode(`${(data?.length ?? 0).toString(8).padStart(11, '0')}\0`),
      124,
    );
    header[156] = (data ? '0' : '5').charCodeAt(0);
    blocks.push(header);
    if (data) {
      const body = new Uint8Array(Math.ceil(data.length / 512) * 512);
      body.set(data);
      blocks.push(body);
    }
  }
  blocks.push(new Uint8Array(1024));
  const tar = new Uint8Array(blocks.reduce((size, block) => size + block.length, 0));
  let offset = 0;
  for (const block of blocks) {
    tar.set(block, offset);
    offset += block.length;
  }
  return tar;
}

/** `icons.tar.gz` with a folder, these icons in it, and a file that is not an icon. */
export async function iconArchive(names: readonly string[]): Promise<ArrayBuffer> {
  const tar = tarFile([
    { name: 'icons/' },
    ...names.map((name) => ({ name: `icons/${name}`, data: pngBytes(name) })),
    { name: 'icons/README.txt', data: new TextEncoder().encode('Icons') },
  ]);
  const stream = new Response(tar).body!.pipeThrough(new CompressionStream('gzip'));
  return new Response(stream).arrayBuffer();
}
