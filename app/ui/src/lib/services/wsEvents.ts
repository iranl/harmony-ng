import type { HubEventMap, HubEventName } from './types';

/** Typed event emitter: one listener set per pushed event name. */
export class HubEventEmitter {
  private readonly listeners = new Map<HubEventName, Set<(event: unknown) => void>>();

  on<K extends HubEventName>(name: K, listener: (event: HubEventMap[K]) => void): () => void {
    const set = this.listeners.get(name) ?? new Set<(event: unknown) => void>();
    set.add(listener as (event: unknown) => void);
    this.listeners.set(name, set);
    return () => {
      set.delete(listener as (event: unknown) => void);
    };
  }

  off<K extends HubEventName>(name: K, listener: (event: HubEventMap[K]) => void): void {
    this.listeners.get(name)?.delete(listener as (event: unknown) => void);
  }

  emit<K extends HubEventName>(name: K, event: HubEventMap[K]): void {
    for (const listener of this.listeners.get(name) ?? []) listener(event);
  }

  clear(): void {
    this.listeners.clear();
  }
}
