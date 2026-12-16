import { untrack } from 'svelte';
import type { Attachment } from 'svelte/attachments';

/**
 * Snackbar queue.
 *
 * One snackbar is shown at a time. An information snackbar stays 4 seconds, one with an action
 * stays 8 seconds; dismissing the current one shows the next immediately.
 */

export interface SnackbarAction {
  label: string;
  onclick: () => void;
}

export interface SnackbarItem {
  id: number;
  message: string;
  action?: SnackbarAction;
  /** How long it stays on screen, in milliseconds. */
  duration: number;
}

export interface SnackbarOptions {
  action?: SnackbarAction;
  /** Overrides the duration chosen from the presence of an action. */
  duration?: number;
}

export const SNACKBAR_INFO_DURATION = 4000;
export const SNACKBAR_ACTION_DURATION = 8000;

export class SnackbarService {
  /** The snackbar on screen, or null when the queue is empty. */
  current: SnackbarItem | null = $state(null);

  private queue: SnackbarItem[] = $state([]);
  /** The heights of the bars that stick to the bottom of the window (Save bars). */
  private bars: (() => number)[] = $state.raw([]);
  private timer: ReturnType<typeof setTimeout> | null = null;
  private timerStartedAt = 0;
  private remaining = 0;
  private nextId = 1;

  /** The room the snackbar leaves under it for the bars stuck to the bottom of the window. */
  get clearance(): number {
    return Math.max(0, ...this.bars.map((height) => height()));
  }

  /**
   * Keeps the snackbar above a bar that sticks to the bottom of the window, as tall as `height()`
   * says, until the returned function removes it. Bars add theirs from an effect, which must not
   * come to depend on the list.
   */
  keepAbove(height: () => number): () => void {
    this.bars = [...untrack(() => this.bars), height];
    return () => {
      this.bars = untrack(() => this.bars).filter((bar) => bar !== height);
    };
  }

  /** Adds a snackbar to the queue and returns its id. */
  show(message: string, options: SnackbarOptions = {}): number {
    const item: SnackbarItem = {
      id: this.nextId++,
      message,
      action: options.action,
      duration:
        options.duration ?? (options.action ? SNACKBAR_ACTION_DURATION : SNACKBAR_INFO_DURATION),
    };

    this.queue.push(item);
    if (!this.current) this.advance();
    return item.id;
  }

  /** Dismisses the snackbar on screen, or removes one still waiting in the queue. */
  dismiss(id?: number): void {
    if (id !== undefined && this.current?.id !== id) {
      this.queue = this.queue.filter((item) => item.id !== id);
      return;
    }

    this.clearTimer();
    this.current = null;
    this.advance();
  }

  /** Stops the countdown of the snackbar on screen, keeping the time it has left. */
  pause(): void {
    if (this.timer === null || this.current === null) return;
    this.remaining = Math.max(0, this.remaining - (Date.now() - this.timerStartedAt));
    clearTimeout(this.timer);
    this.timer = null;
  }

  /** Restarts a paused countdown with the remaining time, not a fresh duration. */
  resume(): void {
    if (this.timer !== null || this.current === null) return;
    this.runTimer(this.current);
  }

  /** Empties the queue and stops the current timer. */
  clear(): void {
    this.clearTimer();
    this.current = null;
    this.queue = [];
  }

  private advance(): void {
    this.clearTimer();
    const [next, ...rest] = this.queue;
    this.queue = rest;
    this.current = next ?? null;
    if (next) {
      this.remaining = next.duration;
      this.runTimer(next);
    }
  }

  private runTimer(item: SnackbarItem): void {
    this.timerStartedAt = Date.now();
    this.timer = setTimeout(() => this.dismiss(item.id), this.remaining);
  }

  private clearTimer(): void {
    if (this.timer !== null) clearTimeout(this.timer);
    this.timer = null;
    this.timerStartedAt = 0;
    this.remaining = 0;
  }
}

/** A failure stays as long as a snackbar with an action: its reason takes longer to read. */
export function showFailure(snackbar: Pick<SnackbarService, 'show'>, message: string): number {
  return snackbar.show(message, { duration: SNACKBAR_ACTION_DURATION });
}

let instance: SnackbarService | null = null;

/** The app's snackbar queue, shown by the app shell's snackbar host. Created on first call. */
export function appSnackbar(): SnackbarService {
  instance ??= new SnackbarService();
  return instance;
}

/**
 * Keeps the snackbar above the bar it is attached to, one that sticks to the bottom of the window
 * (a Save bar), while the bar is mounted, whatever height its text gives it.
 */
export function keepSnackbarAbove(
  snackbar: Pick<SnackbarService, 'keepAbove'> = appSnackbar(),
): Attachment<HTMLElement> {
  return (bar) => {
    let height = $state(bar.offsetHeight);
    const observer = new ResizeObserver(() => (height = bar.offsetHeight));
    observer.observe(bar);
    const release = snackbar.keepAbove(() => height);
    return () => {
      observer.disconnect();
      release();
    };
  };
}
