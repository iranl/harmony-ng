/** One PNG of the stock icon archive, by its base name (`tv.png`). */
export interface IconFile {
  readonly name: string;
  readonly data: Uint8Array<ArrayBuffer>;
}

/** Unzips a gzip file with the browser's own decoder. */
export async function gunzip(bytes: ArrayBuffer): Promise<Uint8Array> {
  const stream = new Response(bytes).body!.pipeThrough(new DecompressionStream('gzip'));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

const BLOCK = 512;
const decoder = new TextDecoder();

/** A NUL-terminated text field of a tar header. */
function field(header: Uint8Array, start: number, length: number): string {
  const bytes = header.subarray(start, start + length);
  const end = bytes.indexOf(0);
  return decoder.decode(end < 0 ? bytes : bytes.subarray(0, end));
}

/**
 * The PNG files of a tar archive (`icons.tar.gz` once unzipped, docs/API.md 1.8), by base name:
 * the archive may keep them in a folder. Other entries (folders, other files) are skipped.
 */
export function untarIcons(tar: Uint8Array): IconFile[] {
  const files: IconFile[] = [];
  for (let offset = 0; offset + BLOCK <= tar.length;) {
    const header = tar.subarray(offset, offset + BLOCK);
    // Two zero blocks end the archive; one is enough to stop.
    if (header.every((byte) => byte === 0)) break;
    const name = field(header, 0, 100);
    const size = parseInt(field(header, 124, 12).trim() || '0', 8);
    const type = String.fromCharCode(header[156]);
    const start = offset + BLOCK;
    const base = name.split('/').pop() ?? '';
    if ((type === '0' || type === '\0') && size > 0 && /\.png$/i.test(base)) {
      files.push({ name: base, data: tar.slice(start, start + size) });
    }
    offset = start + Math.ceil(size / BLOCK) * BLOCK;
  }
  return files;
}
