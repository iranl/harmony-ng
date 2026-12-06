import type { ActivityCurrentState } from './types';

export interface TransitionPollOptions {
  /** Reads the orchestrator state, usually `GET /api/activity` (docs/API.md 4.2). */
  fetch: () => Promise<ActivityCurrentState>;
  /** Poll period while a transition runs and the socket is down; 2000 ms by default. */
  intervalMs?: number;
}

const DEFAULT_INTERVAL_MS = 2000;

/**
 * REST fallback while an activity transition runs without a socket (docs/API.md 4.2). The client
 * decides with `allowed` whether polling makes sense; a failed poll is simply retried next tick.
 */
export class TransitionPoller {
  private timer: ReturnType<typeof setInterval> | null = null;
  private busy = false;
  private generation = 0;

  constructor(
    private readonly options: () => TransitionPollOptions | null,
    private readonly allowed: () => boolean,
    private readonly deliver: (state: ActivityCurrentState) => void,
  ) {}

  start(): void {
    const poll = this.options();
    if (this.timer !== null || !poll || !this.allowed()) return;
    this.timer = setInterval(() => void this.pollOnce(), poll.intervalMs ?? DEFAULT_INTERVAL_MS);
  }

  stop(): void {
    this.generation += 1;
    if (this.timer === null) return;
    clearInterval(this.timer);
    this.timer = null;
  }

  private async pollOnce(): Promise<void> {
    const poll = this.options();
    if (!poll || this.busy || !this.allowed()) return;
    const generation = this.generation;
    this.busy = true;
    try {
      const state = await poll.fetch();
      if (generation === this.generation && this.allowed()) this.deliver(state);
    } catch {
      // The reconnect loop owns unreachable reporting; a failed poll is retried next tick.
    } finally {
      this.busy = false;
    }
  }
}
