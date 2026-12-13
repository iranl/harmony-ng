import { untrack } from 'svelte';
import { firstOfEachId, getInventory } from './devices';
import type { HubHttpClient } from './http';
import type { HubStore } from './hub.svelte';
import type { Device } from './types';

export type InventoryHttp = Pick<HubHttpClient, 'get' | 'baseUrl'>;
export type InventoryHub = Pick<HubStore, 'configRevisions' | 'staleFiles' | 'markFresh'>;

interface Read {
  readonly baseUrl: string;
  readonly done: Promise<void>;
}

/**
 * The Hub's devices (docs/API.md 3.1) for the screens that show them. One read serves every
 * screen; it is read again when the Hub says `devices.json` changed (`config_changed`, 10.10) or
 * may have changed while the socket was down or the Hub was switched (`staleFiles`).
 */
export class InventoryStore {
  /** Null until the active Hub's list was read. */
  devices = $state.raw<readonly Device[] | null>(null);
  /** Why the last read failed; null once a read succeeds. */
  error = $state.raw<unknown>(null);

  private running: Read | null = null;
  private queued: Promise<void> | null = null;
  private loadedFrom: string | null = null;
  /** The count of `config_changed` events naming devices when the last read started. */
  private readRevision = 0;
  /** Whether devices were stale when the last read started: that read refreshes them. */
  private readStale = false;

  constructor(
    private readonly http: InventoryHttp,
    private readonly hub: InventoryHub,
  ) {}

  device(id: string): Device | undefined {
    return this.devices?.find((device) => device.id === id);
  }

  /**
   * Reads the list. A call made while a read of the same Hub runs may follow a change that read
   * missed, so one more read follows it; calls made meanwhile share that one.
   */
  load(): Promise<void> {
    const baseUrl = this.http.baseUrl;
    if (this.running?.baseUrl === baseUrl) {
      const queued: Promise<void> = (this.queued ??= this.running.done.then(() => {
        if (this.queued === queued) this.queued = null;
        // After a switch the new Hub's own read runs instead.
        return this.http.baseUrl === baseUrl ? this.load() : undefined;
      }));
      return queued;
    }
    // The queue belongs to the running read: a read of another Hub starts its own.
    this.queued = null;
    const done = this.read(baseUrl).finally(() => {
      if (this.running?.done === done) this.running = null;
    });
    this.running = { baseUrl, done };
    return done;
  }

  /**
   * Loads the list if it was not read yet, or if the Hub changed it since the last read (also
   * while no screen followed it), and follows the Hub's changes while the calling component lives.
   * Call it while a screen initialises.
   */
  follow(): void {
    $effect(() => {
      const revision = this.hub.configRevisions.devices ?? 0;
      const stale = this.hub.staleFiles.includes('devices');
      untrack(() => {
        // A read of this Hub already running covers an unread list, and a stale one if it was
        // stale when that read started; a change or a stale mark after its start needs one more.
        const reading = this.running?.baseUrl === this.http.baseUrl;
        const changed = revision !== this.readRevision;
        const unread = this.loadedFrom !== this.http.baseUrl;
        if (changed || (stale && !(reading && this.readStale)) || (unread && !reading)) {
          void this.load();
        }
      });
    });
  }

  private async read(baseUrl: string): Promise<void> {
    // Another Hub's devices and error are not shown while this one's are read, and that Hub's
    // list is no longer here: going back to it reads it again.
    if (this.loadedFrom !== baseUrl) {
      this.devices = null;
      this.error = null;
      this.loadedFrom = null;
    }
    this.readStale = this.hub.staleFiles.includes('devices');
    // A failed read still covers this change: its error offers Retry.
    this.readRevision = this.hub.configRevisions.devices ?? 0;
    const wasStale = this.readStale;
    try {
      const inventory = await getInventory(this.http);
      // A reply from the Hub used before a switch: the switch reads the new Hub's list itself.
      if (this.http.baseUrl !== baseUrl) return;
      this.devices = firstOfEachId(inventory.devices ?? []);
      this.loadedFrom = baseUrl;
      this.error = null;
      if (wasStale) this.hub.markFresh(['devices']);
    } catch (error) {
      if (this.http.baseUrl === baseUrl) this.error = error;
    }
  }
}
