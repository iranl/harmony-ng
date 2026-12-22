import { LocalStorageStore, type StorageLike } from '../lib/services/storage';

/** A `localStorage` of its own for one test. */
export function memoryStorage(): StorageLike {
  const items = new Map<string, string>();
  return {
    get length() {
      return items.size;
    },
    key: (index) => [...items.keys()][index] ?? null,
    getItem: (key) => items.get(key) ?? null,
    setItem: (key, value) => void items.set(key, value),
    removeItem: (key) => void items.delete(key),
    clear: () => items.clear(),
  };
}

/** The app storage on a {@link memoryStorage}. */
export const memoryStore = () => new LocalStorageStore(memoryStorage());
