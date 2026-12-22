import type { KeyAction } from '../../lib/services/devices';

/** A repeating key held this long is pressed, and repeats (docs/UI_DESIGN.md 10.1). */
export const REPEAT_DELAY_MS = 400;
/**
 * Then tells the Hub it is still down this often: the Hub stops repeating after 600 ms without a
 * hold, and a code without a repeat sequence goes out once per hold (docs/API.md 5.1).
 */
export const HOLD_BEAT_MS = 180;

/** Sends one part of a press; it reports its own failures and never rejects. */
export type KeySend = (action: KeyAction) => Promise<void>;

/**
 * One key's presses (docs/UI_DESIGN.md 10.1), as the legacy remote's `attachHoldToRepeat`. A key
 * fires when it is let go on the key, as one `tap`: a press that slides off or is taken by a
 * scroll sends nothing. A repeating key held past the delay sends `press`, a `hold` every beat
 * while it stays down, and `release` when it is let go or slides off; the Hub repeats the
 * command natively in between.
 *
 * A short press stays one request so network latency cannot stretch it: a Bluetooth key is down
 * from its `press` to its `release`, and an infrared code repeats until the release arrives.
 */
export class KeyPress {
  private down = false;
  /** Past the delay: the Hub was sent `press` and holds the key until its `release`. */
  private held = false;
  private timer: ReturnType<typeof setTimeout> | undefined;
  /**
   * Press and release go out in order and are never dropped, but for {@link leave}: its release
   * may overtake a press still on its way, and a Bluetooth key then stays down to the Hub's limit;
   * and the press and holds of the hold it ends, still waiting here, are dropped.
   */
  private chain: Promise<void> = Promise.resolve();
  /** A hold waits for no other: one still on its way makes the next beat skip. */
  private holdPending = false;
  /** Counts the presses, each owning what it queues. */
  private presses = 0;
  /** The presses {@link leave} ended: their queued press and holds never go out after their release. */
  private readonly abandoned = new Set<number>();

  constructor(
    private readonly send: KeySend,
    private readonly repeats: boolean,
  ) {}

  /** The finger or button went down on the key. */
  press(): void {
    if (this.down) return;
    this.down = true;
    this.presses += 1;
    if (!this.repeats) return;
    this.timer = setTimeout(() => {
      this.held = true;
      this.queue('press');
      this.timer = setInterval(() => this.beat(), HOLD_BEAT_MS);
    }, REPEAT_DELAY_MS);
  }

  /** It was let go on the key. */
  release(): void {
    if (!this.down) return;
    this.queue(this.end() ? 'release' : 'tap');
  }

  /** It slid off the key, or the browser took the gesture: a tap is dropped, a hold ends. */
  cancel(): void {
    if (!this.down) return;
    if (this.end()) this.queue('release');
  }

  /**
   * The page is closing, or hidden, where a phone may freeze it: a held key's release leaves now,
   * not behind the answers it would wait for, which the page may never get.
   */
  leave(): void {
    if (!this.down) return;
    if (!this.end()) return;
    this.abandoned.add(this.presses);
    void this.send('release');
  }

  /** Ends the press and says whether the key was held. */
  private end(): boolean {
    const held = this.held;
    this.down = false;
    this.held = false;
    // The delay and the beat share the timer: a cleared timeout and a cleared interval alike.
    clearTimeout(this.timer);
    clearInterval(this.timer);
    this.timer = undefined;
    return held;
  }

  private beat(): void {
    if (this.holdPending) return;
    this.holdPending = true;
    void this.queue('hold').then(() => (this.holdPending = false));
  }

  private queue(action: KeyAction): Promise<void> {
    const owner = this.presses;
    const stale = () => this.abandoned.has(owner) && (action === 'press' || action === 'hold');
    this.chain = this.chain.then(() => (stale() ? undefined : this.send(action)));
    return this.chain;
  }
}
