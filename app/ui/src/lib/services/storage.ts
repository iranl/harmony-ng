/**
 * Small synchronous key-value storage used by the web UI.
 *
 * The Tauri shell will provide the same interface with the app's data directory later; nothing
 * outside this module touches `window.localStorage` directly.
 */

export interface KeyValueStorage {
  get(key: string): string | null;
  set(key: string, value: string): void;
  remove(key: string): void;
  keys(): string[];
  clear(): void;
}

/** Prefix shared by every preference the web UI keeps. */
export const APP_STORAGE_PREFIX = 'harmony-ng.';

/** The subset of the DOM `Storage` interface this implementation needs. */
export interface StorageLike {
  readonly length: number;
  key(index: number): string | null;
  getItem(key: string): string | null;
  setItem(key: string, value: string): void;
  removeItem(key: string): void;
  clear(): void;
}

function defaultStorage(): StorageLike | null {
  try {
    if (typeof globalThis.localStorage === 'undefined') return null;
    return globalThis.localStorage;
  } catch {
    // Access is denied in some private modes; the UI then behaves like an empty store.
    return null;
  }
}

/**
 * `localStorage` with an optional prefix so several Hubs can share one origin without colliding.
 * A missing or blocked storage behaves as an empty store instead of breaking the first paint.
 */
export class LocalStorageStore implements KeyValueStorage {
  private readonly storage: StorageLike | null;
  private readonly prefix: string;

  constructor(storage?: StorageLike | null, prefix = APP_STORAGE_PREFIX) {
    this.storage = storage === undefined ? defaultStorage() : storage;
    this.prefix = prefix;
  }

  get(key: string): string | null {
    try {
      return this.storage?.getItem(this.prefix + key) ?? null;
    } catch {
      return null;
    }
  }

  set(key: string, value: string): void {
    try {
      this.storage?.setItem(this.prefix + key, value);
    } catch {
      // Quota exceeded or storage disabled: the in-memory UI state still works.
    }
  }

  remove(key: string): void {
    try {
      this.storage?.removeItem(this.prefix + key);
    } catch {
      // See set().
    }
  }

  keys(): string[] {
    if (!this.storage) return [];
    const keys: string[] = [];
    try {
      for (let index = 0; index < this.storage.length; index += 1) {
        const key = this.storage.key(index);
        if (key !== null && key.startsWith(this.prefix)) {
          keys.push(key.slice(this.prefix.length));
        }
      }
    } catch {
      return [];
    }
    return keys;
  }

  clear(): void {
    for (const key of this.keys()) this.remove(key);
  }
}

let sharedStore: KeyValueStorage | null = null;

/** The UI's shared preference store, created on first use so importing a module touches nothing. */
export function appStorage(): KeyValueStorage {
  sharedStore ??= new LocalStorageStore();
  return sharedStore;
}
