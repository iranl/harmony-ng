import type { BtStatus } from '../../../lib/services/types';
import { statusChanges, type BtLogEvent } from './bt-model';

export interface BtLogEntry extends BtLogEvent {
  readonly id: number;
  /** Milliseconds since the epoch. */
  readonly at: number;
}

/** The legacy log kept its last 2000 characters; a line count bounds it here. */
const MAX_ENTRIES = 200;

/**
 * The Bluetooth page's diagnostics log (docs/UI_INVENTORY.md 8.06): what changed in each status
 * the page receives (`bt_status`, 10.11) and the requests that failed, newest first.
 */
export class BtLog {
  entries = $state.raw<readonly BtLogEntry[]>([]);
  private last: BtStatus | null = null;
  private nextId = 0;

  constructor(private readonly now: () => number = Date.now) {}

  add(event: BtLogEvent): void {
    const entry = { ...event, id: this.nextId++, at: this.now() };
    this.entries = [entry, ...this.entries].slice(0, MAX_ENTRIES);
  }

  /** Logs what changed since the previous status; the first one is only the starting point. */
  follow(status: BtStatus): void {
    for (const event of statusChanges(this.last, status)) this.add(event);
    this.last = status;
  }

  clear(): void {
    this.entries = [];
  }
}
