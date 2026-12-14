import { afterEach, describe, expect, it } from 'vitest';
import { memoryStore } from '../../test/memory-storage';
import { ACTIVE_HUB_KEY, canChooseHub, HubsStore, SAVED_HUBS_KEY } from './hubs.svelte';
import { appTokenIdKey, SESSION_TOKEN_KEY } from './session.svelte';

const newStorage = memoryStore;

describe('HubsStore', () => {
  it('talks to the page Hub until another is chosen', () => {
    const hubs = new HubsStore(newStorage());

    expect([hubs.hubs, hubs.active, hubs.baseUrl, hubs.tokenKey]).toEqual([
      [],
      null,
      '',
      SESSION_TOKEN_KEY,
    ]);
  });

  it('keeps the saved Hubs and the active one for the next start', () => {
    const storage = newStorage();
    const first = new HubsStore(storage);
    const hub = first.add(' Living room ', '192.168.1.20');

    expect(first.select(hub.id)).toBe(true);

    const next = new HubsStore(storage);
    expect(next.hubs).toEqual([
      { id: hub.id, name: 'Living room', url: 'http://192.168.1.20:8089' },
    ]);
    expect(next.active).toEqual(hub);
    expect(next.baseUrl).toBe('http://192.168.1.20:8089');
    expect(next.tokenKey).toBe(`${SESSION_TOKEN_KEY}.${hub.id}`);
  });

  it('keeps one entry per address, renamed by a second add', () => {
    const hubs = new HubsStore(newStorage());
    const first = hubs.add('Hub', '192.168.1.20');

    const again = hubs.add('Bedroom', 'http://192.168.1.20:8089/');

    expect(again.id).toBe(first.id);
    expect(hubs.hubs).toEqual([{ id: first.id, name: 'Bedroom', url: 'http://192.168.1.20:8089' }]);
  });

  it('names a Hub by its address when no name is given, and refuses a bad address', () => {
    const hubs = new HubsStore(newStorage());

    expect(hubs.add('  ', 'hub.local').name).toBe('http://hub.local:8089');
    expect(() => hubs.add('Hub', 'hub/app')).toThrow('Not a Hub address');
    expect(hubs.hubs).toHaveLength(1);
  });

  it('chooses only a saved Hub, and goes back to the page Hub with null', () => {
    const storage = newStorage();
    const hubs = new HubsStore(storage);
    const hub = hubs.add('Hub', 'hub.local');
    hubs.select(hub.id);

    expect(hubs.select('hub-unknown')).toBe(false);
    expect(hubs.activeId).toBe(hub.id);

    expect(hubs.select(null)).toBe(true);
    expect(hubs.baseUrl).toBe('');
    expect(storage.get(ACTIVE_HUB_KEY)).toBeNull();
  });

  it('forgets a removed Hub with its token, and the page Hub takes over from the active one', () => {
    const storage = newStorage();
    const hubs = new HubsStore(storage);
    const kept = hubs.add('Kept', 'kept.local');
    const gone = hubs.add('Gone', 'gone.local');
    hubs.select(gone.id);
    hubs.saveLogin(gone.id, { token: 'pat_gone', tokenId: 'tok_gone' });

    hubs.remove(gone.id);

    expect(hubs.hubs).toEqual([kept]);
    expect(hubs.activeId).toBeNull();
    expect(storage.get(`${SESSION_TOKEN_KEY}.${gone.id}`)).toBeNull();
    expect(storage.get(appTokenIdKey(gone.id))).toBeNull();
    expect(new HubsStore(storage).hubs).toEqual([kept]);
  });

  it('ignores stored entries that are not Hubs, and an active id no longer saved', () => {
    const storage = newStorage();
    storage.set(
      SAVED_HUBS_KEY,
      JSON.stringify([
        { id: 'hub-a', name: 'A', url: 'http://a.local:8089' },
        { id: 'hub-b', name: 'B', url: 'not a url' },
        { id: 3, name: 'C', url: 'http://c.local:8089' },
        { id: '', name: 'D', url: 'http://d.local:8089' },
        null,
      ]),
    );
    storage.set(ACTIVE_HUB_KEY, 'hub-b');

    const hubs = new HubsStore(storage);

    expect(hubs.hubs.map((hub) => hub.id)).toEqual(['hub-a']);
    expect(hubs.activeId).toBeNull();
  });

  it('starts empty from a stored list that is not JSON', () => {
    const storage = newStorage();
    storage.set(SAVED_HUBS_KEY, '{oops');

    expect(new HubsStore(storage).hubs).toEqual([]);
  });

  it('keeps the app token of each saved Hub, never for the page Hub', () => {
    const storage = newStorage();
    const hubs = new HubsStore(storage);
    const hub = hubs.add('Hub', 'hub.local');
    expect(hubs.tokenIdKey).toBeNull();

    hubs.saveLogin(hub.id, { token: 'pat_a', tokenId: 'tok_a' });
    hubs.select(hub.id);

    expect(hubs.login(hub.id)).toEqual({ token: 'pat_a', tokenId: 'tok_a' });
    expect(storage.get(hubs.tokenKey)).toBe('pat_a');
    expect(storage.get(hubs.tokenIdKey!)).toBe('tok_a');

    hubs.forgetLogin(hub.id);
    expect(hubs.login(hub.id)).toBeNull();
  });

  it('renames a Hub or moves it to another address, never onto another saved Hub', () => {
    const hubs = new HubsStore(newStorage());
    const hub = hubs.add('Hub', 'hub.local');
    const other = hubs.add('Other', 'other.local');

    expect(hubs.update(hub.id, 'Den', '10.0.0.5')).toEqual({
      id: hub.id,
      name: 'Den',
      url: 'http://10.0.0.5:8089',
    });
    expect(() => hubs.update(hub.id, 'Den', other.url)).toThrow('Already saved');
    expect(() => hubs.update(hub.id, 'Den', 'a/b')).toThrow('Not a Hub address');
    expect(hubs.hubs.map((saved) => saved.url)).toEqual(['http://10.0.0.5:8089', other.url]);
  });
});

describe('canChooseHub', () => {
  afterEach(() => {
    delete (globalThis as Record<string, unknown>)['__TAURI_INTERNALS__'];
  });

  it('is true in a wrapped app and on a development server, false on a page a Hub served', () => {
    expect(canChooseHub({ hostname: '192.168.1.20' })).toBe(false);
    expect(canChooseHub({ hostname: 'localhost' })).toBe(true);
    expect(canChooseHub({ hostname: '127.0.0.1' })).toBe(true);

    (globalThis as Record<string, unknown>)['__TAURI_INTERNALS__'] = {};
    expect(canChooseHub({ hostname: 'tauri.localhost' })).toBe(true);
  });
});
