import { untrack } from 'svelte';
import { getInventory } from './devices';
import type { HubHttpClient } from './http';
import type { HubStore } from './hub.svelte';
import type { Device } from './types';

export type InventoryHttp = Pick<HubHttpClient, 'get' | 'baseUrl'>;
export type InventoryHub = Pick<HubStore, 'configChanged' | 'staleFiles' | 'markFresh'>;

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

  private running: { readonly baseUrl: string; readonly done: Promise<void> } | null = null;
  private queued: Promise<void> | null = null;
  private loadedFrom: string | null = null;
  /** The last `config_changed` when the last read started: that read reflects it. */
  private readAt: InventoryHub['configChanged'] = null;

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
    if (this.running?.baseUrl === this.http.baseUrl) {
      this.queued ??= this.running.done.then(() => {
        this.queued = null;
        return this.load();
      });
      return this.queued;
    }
    const baseUrl = this.http.baseUrl;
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
      const event = this.hub.configChanged;
      const changed = event !== this.readAt && event?.files.includes('devices') === true;
      const stale = this.hub.staleFiles.includes('devices');
      untrack(() => {
        // A read of this Hub already running covers a stale or unread list, not a newer change.
        const reading = this.running?.baseUrl === this.http.baseUrl;
        const unread = this.loadedFrom !== this.http.baseUrl;
        if (changed || ((stale || unread) && !reading)) void this.load();
      });
    });
  }

  private async read(baseUrl: string): Promise<void> {
    // Another Hub's devices are not shown while this one's are read.
    if (this.loadedFrom !== baseUrl) this.devices = null;
    const wasStale = this.hub.staleFiles.includes('devices');
    // A failed read still covers this change: its error offers Retry.
    this.readAt = this.hub.configChanged;
    try {
      const inventory = await getInventory(this.http);
      // A reply from the Hub used before a switch: the switch reads the new Hub's list itself.
      if (this.http.baseUrl !== baseUrl) return;
      this.devices = inventory.devices ?? [];
      this.loadedFrom = baseUrl;
      this.error = null;
      if (wasStale) this.hub.markFresh(['devices']);
    } catch (error) {
      if (this.http.baseUrl === baseUrl) this.error = error;
    }
  }
}
