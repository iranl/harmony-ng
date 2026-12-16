import { isRecord } from '../util/guards';
import { parseIrFile, type IrFileCommand, type IrFileFormat } from './ir-files';
import { Mirror } from './mirror';

/**
 * The community infrared databases, read on the Internet only when asked, as the legacy client
 * reads them (android-app/src/irdb.js): each one's list of files, searched here, and a file's
 * commands. Untrusted: read with guards.
 */
export type CommunitySource = IrFileFormat;

export const COMMUNITY_SOURCES: readonly CommunitySource[] = ['flipper', 'irdb', 'lirc', 'smartir'];

export interface CommunityFile {
  readonly source: CommunitySource;
  /** Its path in the repository. */
  readonly path: string;
  /** What it is for, as the database names it. */
  readonly label: string;
}

/** Where each database's files are, and the list of them (GitHub's tree or its own index). */
const REPOSITORIES: Readonly<Record<CommunitySource, { files: string[]; index: string[] }>> = {
  flipper: {
    files: [
      'https://cdn.jsdelivr.net/gh/Lucaslhm/Flipper-IRDB@main/',
      'https://raw.githubusercontent.com/Lucaslhm/Flipper-IRDB/main/',
    ],
    index: ['https://api.github.com/repos/Lucaslhm/Flipper-IRDB/git/trees/'],
  },
  irdb: {
    files: [
      'https://cdn.jsdelivr.net/gh/probonopd/irdb@master/codes/',
      'https://raw.githubusercontent.com/probonopd/irdb/master/codes/',
    ],
    index: [],
  },
  lirc: {
    files: [
      'https://cdn.jsdelivr.net/gh/probonopd/lirc-remotes@master/',
      'https://raw.githubusercontent.com/probonopd/lirc-remotes/master/',
    ],
    index: ['https://api.github.com/repos/probonopd/lirc-remotes/git/trees/'],
  },
  smartir: {
    files: [
      'https://cdn.jsdelivr.net/gh/smartHomeHub/SmartIR@master/',
      'https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/',
    ],
    index: [],
  },
};

/** The SmartIR pages that list its codes, by brand: one per kind of device. */
const SMARTIR_DOCS = ['CLIMATE.md', 'MEDIA_PLAYER.md', 'FAN.md', 'LIGHT.md'];

/** The most files a search lists (legacy `rankIrdEntries`). */
const SEARCH_LIMIT = 100;

/** A path inside a repository: its own folders and files, nothing that leaves it. */
const safePath = (path: string): boolean =>
  path !== '' && !/^\/|\\|[?#]|%2e/i.test(path) && !path.split('/').includes('..');

/** A file's path as a label: its folders and its name, without the extension. */
const pathLabel = (path: string) =>
  path
    .replace(/\.[^./]+$/, '')
    .split('/')
    .join(' › ');

/** The files of a GitHub tree (`git/trees/<branch>?recursive=1`) that end with `extension`. */
export function readTree(
  source: CommunitySource,
  data: unknown,
  extension: string,
): CommunityFile[] {
  const tree = isRecord(data) && Array.isArray(data['tree']) ? data['tree'] : [];
  return tree
    .filter(isRecord)
    .filter((entry) => entry['type'] === 'blob' && typeof entry['path'] === 'string')
    .map((entry) => String(entry['path']))
    .filter((path) => path.endsWith(extension) && safePath(path))
    .map((path) => ({ source, path, label: pathLabel(path) }));
}

/** probonopd/irdb's own index: one CSV path a line. */
export function readIrdbIndex(text: string): CommunityFile[] {
  return text
    .split('\n')
    .map((line) => line.trim())
    .filter((path) => path.endsWith('.csv') && safePath(path))
    .map((path) => ({ source: 'irdb', path, label: pathLabel(path) }));
}

/**
 * A SmartIR page: `#### Brand` headings, then table rows (their outer `|` may be left out) that
 * link a code file, with its models.
 * The label is the brand, the models and the code, as the legacy client gives it.
 */
export function readSmartIrDoc(text: string): CommunityFile[] {
  const files: CommunityFile[] = [];
  let brand = '';
  for (const line of text.split('\n')) {
    const heading = /^#{2,4}\s+(.+)/.exec(line);
    if (heading) {
      brand = heading[1].trim();
      continue;
    }
    const row = /^\|?\s*\[(\d+)\]\(\.\.\/(codes\/[\w/]+\.json)\)\s*\|\s*([^|]*)/.exec(line);
    if (!row || !brand || !safePath(row[2])) continue;
    const models = row[3]
      .replace(/<br\s*\/?>/gi, ', ')
      .replace(/<[^>]*>/g, '')
      .replace(/\s+/g, ' ')
      .trim();
    files.push({ source: 'smartir', path: row[2], label: `${brand} – ${models} (${row[1]})` });
  }
  return files;
}

/** What a search found: the first files, and how many match in all. */
export interface FileSearch {
  readonly files: CommunityFile[];
  readonly total: number;
}

/** The files whose label holds every word of the query, case aside; all without one. */
export function searchFiles(files: readonly CommunityFile[], query: string): FileSearch {
  const words = query.toLowerCase().split(/\s+/).filter(Boolean);
  const found = files.filter(({ label }) =>
    words.every((word) => label.toLowerCase().includes(word)),
  );
  return { files: found.slice(0, SEARCH_LIMIT), total: found.length };
}

/** The databases, each list and file read once per object. */
export class CommunityIr {
  private readonly mirrors: Record<CommunitySource, { files: Mirror; index: Mirror }>;

  constructor(download?: typeof fetch) {
    const mirrors = (source: CommunitySource) => ({
      files: new Mirror(REPOSITORIES[source].files, download),
      index: new Mirror(REPOSITORIES[source].index, download),
    });
    this.mirrors = {
      flipper: mirrors('flipper'),
      irdb: mirrors('irdb'),
      lirc: mirrors('lirc'),
      smartir: mirrors('smartir'),
    };
  }

  /** A database's files. */
  async files(source: CommunitySource): Promise<CommunityFile[]> {
    const { files, index } = this.mirrors[source];
    switch (source) {
      case 'flipper':
        return readTree(source, await index.json('main?recursive=1'), '.ir');
      case 'lirc':
        return readTree(source, await index.json('master?recursive=1'), '.conf');
      case 'irdb':
        return readIrdbIndex(await files.text('index'));
      case 'smartir': {
        const pages = await Promise.all(SMARTIR_DOCS.map((doc) => files.text(`docs/${doc}`)));
        return pages.flatMap(readSmartIrDoc);
      }
    }
  }

  /** A file's commands. */
  async commands(file: CommunityFile): Promise<IrFileCommand[]> {
    if (!safePath(file.path)) throw new Error('Not a file of the database');
    return parseIrFile(file.source, await this.mirrors[file.source].files.text(file.path));
  }
}

let appCommunity: CommunityIr | null = null;

/** The app's databases, created on first use: what they read serves every screen. */
export function appCommunityIr(): CommunityIr {
  appCommunity ??= new CommunityIr();
  return appCommunity;
}
