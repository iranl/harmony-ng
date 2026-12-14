import { appHubHttp } from './app-hub';
import type { HubHttpClient } from './http';
import { gunzip, untarIcons, type IconFile } from './icon-archive';

/** Where the cached icons are kept: the app's own copy of the stock icon set, by file name. */
export interface IconStore {
  count(): Promise<number>;
  putAll(files: readonly IconFile[]): Promise<void>;
  clear(): Promise<void>;
}

// A database of its own, so clearing it touches nothing else of the app.
const DB_NAME = 'harmony-ng-icons';
const STORE_NAME = 'icons';

function settled<T>(request: IDBRequest<T>): Promise<T> {
  return new Promise((resolve, reject) => {
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error ?? new Error('IndexedDB request failed'));
  });
}

/** The icons in the browser's IndexedDB, one PNG blob per file name. Opened on first use. */
export function indexedDbIconStore(): IconStore {
  let db: Promise<IDBDatabase> | null = null;
  const open = () => {
    db ??= new Promise((resolve, reject) => {
      const request = indexedDB.open(DB_NAME, 1);
      request.onupgradeneeded = () => request.result.createObjectStore(STORE_NAME);
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => reject(request.error ?? new Error('IndexedDB unavailable'));
    });
    return db;
  };
  const transaction = async (mode: IDBTransactionMode) =>
    (await open()).transaction(STORE_NAME, mode).objectStore(STORE_NAME);

  return {
    count: async () => settled((await transaction('readonly')).count()),
    async putAll(files) {
      const store = await transaction('readwrite');
      const done = new Promise<void>((resolve, reject) => {
        store.transaction.oncomplete = () => resolve();
        store.transaction.onerror = () => reject(store.transaction.error);
      });
      for (const { name, data } of files) {
        store.put(new Blob([data], { type: 'image/png' }), name);
      }
      await done;
    },
    clear: async () => void (await settled((await transaction('readwrite')).clear())),
  };
}

/** A sync under way: the archive downloading, then its icons stored, `done` of `total`. */
export type IconSync = { phase: 'download' } | { phase: 'store'; done: number; total: number };

/** Icons stored per write: each write is one transaction, and the meter moves between them. */
const BATCH = 100;

/** The archive is about 2 MB: more than a JSON answer's time on a slow network. */
const ARCHIVE_TIMEOUT_MS = 60_000;

/**
 * The stock icon set kept on this device (docs/UI_INVENTORY.md 16.20; the legacy app's
 * `icon-cache.js`), so a wrapped app draws the icons without the Hub: filled from the Hub's
 * archive, and cleared on demand. The legacy app could also download the archive from the update
 * source, but no source publishes it (it holds Logitech's icons, docs/API.md 2.1).
 */
export class IconCache {
  /** Icons kept; null until read. */
  count = $state<number | null>(null);
  sync = $state.raw<IconSync | null>(null);

  constructor(
    private readonly store: IconStore,
    private readonly http: Pick<HubHttpClient, 'getBytes'>,
  ) {}

  async load(): Promise<void> {
    this.count = await this.store.count();
  }

  /**
   * Downloads the Hub's archive (docs/API.md 1.8) and keeps its icons. Resolves with how many it
   * held; a Hub without the archive answers 404.
   */
  async syncFromHub(): Promise<number> {
    this.sync = { phase: 'download' };
    try {
      const archive = await this.http.getBytes('/api/icons/archive', {
        timeoutMs: ARCHIVE_TIMEOUT_MS,
      });
      const files = untarIcons(await gunzip(archive));
      for (let done = 0; done < files.length; done += BATCH) {
        this.sync = { phase: 'store', done, total: files.length };
        await this.store.putAll(files.slice(done, done + BATCH));
      }
      this.count = await this.store.count();
      return files.length;
    } finally {
      this.sync = null;
    }
  }

  async clear(): Promise<void> {
    await this.store.clear();
    this.count = 0;
  }
}

let cache: IconCache | null = null;

/** The app's icon cache, in IndexedDB, filled from the active Hub. Created on first use. */
export function appIconCache(): IconCache {
  cache ??= new IconCache(indexedDbIconStore(), appHubHttp);
  return cache;
}
