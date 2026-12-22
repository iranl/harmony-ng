import { flushSync } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { inventoryFixture } from '../../test/fixtures/inventory';
import { HubError } from './http';
import { InventoryStore, type InventoryHttp, type InventoryHub } from './inventory.svelte';
import type { ConfigFileName, Inventory } from './types';

function deferred<T>() {
  let resolve: (value: T) => void = () => {};
  const promise = new Promise<T>((done) => (resolve = done));
  return { promise, resolve };
}

class FakeHub implements InventoryHub {
  configRevisions = $state.raw<InventoryHub['configRevisions']>({});
  staleFiles = $state<ConfigFileName[]>([]);
  markFresh = vi.fn((files: readonly ConfigFileName[]) => {
    this.staleFiles = this.staleFiles.filter((file) => !files.includes(file));
  });
}

/** A `config_changed` event naming `files`, counted as the Hub store counts it. */
function changed(hub: FakeHub, files: ConfigFileName[]): void {
  hub.configRevisions = {
    ...hub.configRevisions,
    ...Object.fromEntries(files.map((file) => [file, (hub.configRevisions[file] ?? 0) + 1])),
  };
}

const cleanups: (() => void)[] = [];
afterEach(() => cleanups.splice(0).forEach((cleanup) => cleanup()));

function setup() {
  const http = { baseUrl: '', get: vi.fn(async (): Promise<Inventory> => inventoryFixture) };
  const hub = new FakeHub();
  const store = new InventoryStore(http as unknown as InventoryHttp, hub);
  return { http, hub, store };
}

/** What a screen does while it initialises. */
function follow(store: InventoryStore): void {
  cleanups.push($effect.root(() => store.follow()));
  flushSync();
}

describe('InventoryStore', () => {
  it('reads the devices once a screen follows them', async () => {
    const { http, store } = setup();

    follow(store);
    await vi.waitFor(() => expect(store.devices).toEqual(inventoryFixture.devices));

    expect(http.get).toHaveBeenCalledOnce();
    expect(http.get).toHaveBeenCalledWith('/api/inventory');
    expect(store.device('2002')?.name).toBe('Media Player');
  });

  it('keeps the first device of an id, as the Hub does', async () => {
    const { http, store } = setup();
    const [tv] = inventoryFixture.devices;
    http.get.mockResolvedValueOnce({ devices: [tv, { ...tv, name: 'Imported TV' }] });

    await store.load();

    expect(store.devices).toEqual([tv]);
  });

  it('does not read again for the next screen', async () => {
    const { http, store } = setup();
    await store.load();

    follow(store);

    expect(http.get).toHaveBeenCalledOnce();
  });

  it('reads again when the Hub changed devices.json, not for another file', async () => {
    const { http, hub, store } = setup();
    follow(store);
    await vi.waitFor(() => expect(store.devices).not.toBeNull());

    changed(hub, ['activities']);
    flushSync();
    expect(http.get).toHaveBeenCalledOnce();

    changed(hub, ['devices']);
    flushSync();
    await vi.waitFor(() => expect(http.get).toHaveBeenCalledTimes(2));
  });

  it('reads again a list the Hub changed while no screen followed it', async () => {
    const { http, hub, store } = setup();
    follow(store);
    await vi.waitFor(() => expect(store.devices).not.toBeNull());
    cleanups.splice(0).forEach((cleanup) => cleanup());

    changed(hub, ['devices']);
    flushSync();
    expect(http.get).toHaveBeenCalledOnce();
    follow(store);

    await vi.waitFor(() => expect(store.devices).not.toBeNull());
    await vi.waitFor(() => expect(http.get).toHaveBeenCalledTimes(2));
    await new Promise((settled) => setTimeout(settled, 0));
    // That read covered the change: the next screen reads nothing.
    follow(store);
    expect(http.get).toHaveBeenCalledTimes(2);
  });

  it('reads again a list changed while no screen followed it, after a change to another file', async () => {
    const { http, hub, store } = setup();
    follow(store);
    await vi.waitFor(() => expect(store.devices).not.toBeNull());
    cleanups.splice(0).forEach((cleanup) => cleanup());

    changed(hub, ['devices']);
    changed(hub, ['activities']);
    follow(store);

    await vi.waitFor(() => expect(http.get).toHaveBeenCalledTimes(2));
  });

  it('reads once more for a list marked stale while a read runs, then marks it fresh', async () => {
    const { http, hub, store } = setup();
    const first = deferred<Inventory>();
    http.get.mockReturnValueOnce(first.promise);
    follow(store);

    hub.staleFiles = ['devices'];
    flushSync();
    first.resolve({ devices: [] });

    await vi.waitFor(() => expect(hub.markFresh).toHaveBeenCalledWith(['devices']));
    expect(http.get).toHaveBeenCalledTimes(2);
    expect(store.devices).toEqual(inventoryFixture.devices);
  });

  it('reads once for a screen that opens while the first read runs', async () => {
    const { http, store } = setup();

    follow(store);
    follow(store);
    await vi.waitFor(() => expect(store.devices).not.toBeNull());

    expect(http.get).toHaveBeenCalledOnce();
  });

  it('reads once after a Hub switch made every file stale', async () => {
    const { http, hub, store } = setup();
    await store.load();
    http.baseUrl = 'http://hub-b:8089';
    hub.staleFiles = ['devices', 'activities', 'settings', 'remote_map'];

    follow(store);
    await vi.waitFor(() => expect(hub.markFresh).toHaveBeenCalledWith(['devices']));

    expect(http.get).toHaveBeenCalledTimes(2);
  });

  it('reads a stale list again and marks it fresh', async () => {
    const { http, hub, store } = setup();
    follow(store);
    await vi.waitFor(() => expect(store.devices).not.toBeNull());

    hub.staleFiles = ['devices', 'settings'];
    flushSync();

    await vi.waitFor(() => expect(hub.markFresh).toHaveBeenCalledWith(['devices']));
    expect(http.get).toHaveBeenCalledTimes(2);
    expect(hub.staleFiles).toEqual(['settings']);
  });

  it('reads once more after a read that a change may have missed', async () => {
    const { http, store } = setup();
    const first = deferred<Inventory>();
    http.get.mockReturnValueOnce(first.promise);

    const running = store.load();
    const again = store.load();
    const shared = store.load();
    first.resolve({ devices: [] });
    await Promise.all([running, again, shared]);

    expect(http.get).toHaveBeenCalledTimes(2);
    expect(store.devices).toEqual(inventoryFixture.devices);
  });

  it('keeps the list and says why when a read fails', async () => {
    const { http, store } = setup();
    await store.load();
    const error = new HubError('network', 'Cannot reach the Hub');
    http.get.mockRejectedValueOnce(error);

    await store.load();

    expect(store.devices).toEqual(inventoryFixture.devices);
    expect(store.error).toBe(error);
    await store.load();
    expect(store.error).toBeNull();
  });

  it('does not show the previous Hub error while the next Hub is read', async () => {
    const { http, store } = setup();
    http.get.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    await store.load();

    http.baseUrl = 'http://hub-b:8089';
    const fromB = store.load();

    expect(store.error).toBeNull();
    await fromB;
  });

  it('runs no read for the previous Hub queued read after a switch', async () => {
    const { http, store } = setup();
    const late = deferred<Inventory>();
    http.get.mockReturnValueOnce(late.promise);
    const fromA = store.load();
    const queuedA = store.load();

    http.baseUrl = 'http://hub-b:8089';
    const readB = deferred<Inventory>();
    http.get.mockReturnValueOnce(readB.promise);
    const fromB = store.load();
    const queuedB = store.load();
    expect(queuedB).not.toBe(queuedA);
    late.resolve(inventoryFixture);
    await Promise.all([fromA, queuedA]);
    expect(store.load()).toBe(queuedB);
    readB.resolve({ devices: [] });
    await Promise.all([fromB, queuedB]);

    // A's first read, B's read and the one queued behind it: nothing more for A's queue.
    expect(http.get).toHaveBeenCalledTimes(3);
  });

  it('reads a Hub again when it comes back after a switch whose read failed', async () => {
    const { http, store } = setup();
    await store.load();
    http.baseUrl = 'http://hub-b:8089';
    http.get.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    await store.load();

    http.baseUrl = '';
    follow(store);

    await vi.waitFor(() => expect(store.devices).toEqual(inventoryFixture.devices));
    expect(http.get).toHaveBeenCalledTimes(3);
  });

  it('drops the previous Hub list and its late reply after a switch', async () => {
    const { http, store } = setup();
    await store.load();
    const late = deferred<Inventory>();
    http.get.mockReturnValueOnce(late.promise);
    const fromA = store.load();

    http.baseUrl = 'http://hub-b:8089';
    http.get.mockResolvedValueOnce({ devices: [] });
    const fromB = store.load();
    expect(store.devices).toBeNull();
    await fromB;
    late.resolve(inventoryFixture);
    await fromA;

    expect(store.devices).toEqual([]);
  });
});
