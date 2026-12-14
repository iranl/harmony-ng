import { describe, expect, it, vi } from 'vitest';
import { iconArchive } from '../../test/fixtures/icon-archive';
import { HubError } from './http';
import type { IconFile } from './icon-archive';
import { IconCache, type IconStore } from './icon-cache.svelte';

/** An icon store in memory, recording each write. */
function memoryStore() {
  const icons = new Map<string, Uint8Array>();
  const writes: string[][] = [];
  const store: IconStore = {
    count: async () => icons.size,
    async putAll(files: readonly IconFile[]) {
      writes.push(files.map(({ name }) => name));
      for (const { name, data } of files) icons.set(name, data);
    },
    clear: async () => icons.clear(),
  };
  return { store, icons, writes };
}

const names = (count: number) => Array.from({ length: count }, (_, index) => `icon${index}.png`);

function setup(archive: Promise<ArrayBuffer>) {
  const memory = memoryStore();
  const http = { getBytes: vi.fn(() => archive) };
  return { ...memory, http, cache: new IconCache(memory.store, http) };
}

describe('IconCache', () => {
  it('keeps the icons of the Hub archive, a hundred per write, and counts them', async () => {
    const { cache, http, icons, writes } = setup(iconArchive(names(250)));
    await cache.load();
    expect(cache.count).toBe(0);

    expect(await cache.syncFromHub()).toBe(250);

    expect(http.getBytes).toHaveBeenCalledWith('/api/icons/archive', { timeoutMs: 60000 });
    expect(writes.map((batch) => batch.length)).toEqual([100, 100, 50]);
    expect(icons.has('icon249.png')).toBe(true);
    expect(cache).toMatchObject({ count: 250, sync: null });
  });

  it('shows the download, then each write of the sync', async () => {
    const { cache, store } = setup(iconArchive(names(150)));
    const seen: unknown[] = [];
    const putAll = store.putAll.bind(store);
    store.putAll = async (files) => {
      seen.push(cache.sync);
      await putAll(files);
    };

    const sync = cache.syncFromHub();
    expect(cache.sync).toEqual({ phase: 'download' });
    await sync;

    expect(seen).toEqual([
      { phase: 'store', done: 0, total: 150 },
      { phase: 'store', done: 100, total: 150 },
    ]);
  });

  it('keeps what it had when the Hub has no archive', async () => {
    const { cache, icons } = setup(
      Promise.reject(new HubError('http', 'Not found', { status: 404 })),
    );
    icons.set('tv.png', new Uint8Array([1]));

    await expect(cache.syncFromHub()).rejects.toMatchObject({ status: 404 });

    expect(icons.size).toBe(1);
    expect(cache.sync).toBeNull();
  });

  it('clears the icons kept', async () => {
    const { cache, icons } = setup(iconArchive(names(3)));
    await cache.syncFromHub();

    await cache.clear();

    expect(icons.size).toBe(0);
    expect(cache.count).toBe(0);
  });
});
