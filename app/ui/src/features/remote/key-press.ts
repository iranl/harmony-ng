import type { KeyAction } from '../../lib/services/devices';

/** A held repeating key starts its holds after this (docs/UI_DESIGN.md 10.1). */
export const REPEAT_DELAY_MS = 400;
/**
 * Then tells the Hub it is still down this often: the Hub stops repeating after 600 ms without a
 * hold, and a code without a repeat sequence goes out once per hold (docs/API.md 5.1).
 */
export const HOLD_BEAT_MS = 180;

/** Sends one part of a press; it reports its own failures and never rejects. */
export type KeySend = (action: KeyAction) => Promise<void>;

/**
 * One key's presses (docs/UI_DESIGN.md 10.1). A key that does not repeat fires once, when it is
 * let go on the key: a press that slides off or is taken by a scroll sends nothing. A repeating
 * key fires on touch: `press` at once, `hold` while it stays down, `release` when it is let go or
 * slides off, and the Hub repeats the command natively in between.
 */
export class KeyPress {
  private down = false;
  private timer: ReturnType<typeof setTimeout> | undefined;
  /** Press and release go out in order and are never dropped. */
  private chain: Promise<void> = Promise.resolve();
  /** A hold waits for no other: one still on its way makes the next beat skip. */
  private holdPending = false;

  constructor(
    private readonly send: KeySend,
    private readonly repeats: boolean,
  ) {}

  /** The finger or button went down on the key. */
  press(): void {
    if (this.down) return;
    this.down = true;
    if (!this.repeats) return;
    this.queue('press');
    this.timer = setTimeout(() => {
      this.timer = setInterval(() => this.beat(), HOLD_BEAT_MS);
      this.beat();
    }, REPEAT_DELAY_MS);
  }

  /** It was let go on the key. */
  release(): void {
    if (!this.down) return;
    this.end();
    this.queue(this.repeats ? 'release' : 'tap');
  }

  /** It slid off the key, or the browser took the gesture: a tap is dropped, a hold ends. */
  cancel(): void {
    if (!this.down) return;
    this.end();
    if (this.repeats) this.queue('release');
  }

  private end(): void {
    this.down = false;
    // The delay and the beat share the timer: a cleared timeout and a cleared interval alike.
    clearTimeout(this.timer);
    clearInterval(this.timer);
    this.timer = undefined;
  }

  private beat(): void {
    if (this.holdPending) return;
    this.holdPending = true;
    void this.queue('hold').then(() => (this.holdPending = false));
  }

  private queue(action: KeyAction): Promise<void> {
    this.chain = this.chain.then(() => this.send(action));
    return this.chain;
  }
}
