import { afterEach, describe, expect, it } from 'vitest';
import { APP_STORAGE_PREFIX, LocalStorageStore, appStorage } from './storage';

const stores: LocalStorageStore[] = [];

function createStore(prefix = 'test:'): LocalStorageStore {
  const store = new LocalStorageStore(globalThis.localStorage, prefix);
  stores.push(store);
  return store;
}

afterEach(() => {
  for (const store of stores) store.clear();
  stores.length = 0;
  globalThis.localStorage.clear();
});

describe('LocalStorageStore', () => {
  it('stores, reads and removes string values', () => {
    const store = createStore();

    store.set('active-hub', '{"host":"192.0.2.20"}');
    expect(store.get('active-hub')).toBe('{"host":"192.0.2.20"}');

    store.remove('active-hub');
    expect(store.get('active-hub')).toBeNull();
  });

  it('keeps its prefix to itself', () => {
    const first = createStore('first:');
    const second = createStore('second:');

    first.set('token', 'one');
    second.set('token', 'two');
    globalThis.localStorage.setItem('unrelated', 'keep');

    expect(first.get('token')).toBe('one');
    expect(second.get('token')).toBe('two');
    expect(first.keys()).toEqual(['token']);

    first.clear();

    expect(first.get('token')).toBeNull();
    expect(second.get('token')).toBe('two');
    expect(globalThis.localStorage.getItem('unrelated')).toBe('keep');
  });

  it('behaves like an empty store when storage is unavailable', () => {
    const store = new LocalStorageStore(null);

    expect(store.get('anything')).toBeNull();
    expect(() => store.set('anything', 'value')).not.toThrow();
    expect(store.keys()).toEqual([]);
  });

  it('keeps app preferences under the shared prefix', () => {
    const store = appStorage();

    store.set('theme', 'light');

    expect(globalThis.localStorage.getItem(`${APP_STORAGE_PREFIX}theme`)).toBe('light');
  });
});
