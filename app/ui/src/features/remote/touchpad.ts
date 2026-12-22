import type { BtMouseButton, BtMouseReport } from '../../lib/services/bluetooth';
import type { KeyValueStorage } from '../../lib/services/storage';

/** The speeds offered, as the legacy page's (UI_INVENTORY 9.05): moves are multiplied by it. */
export const TOUCHPAD_SPEEDS = [3, 4, 5, 6, 8, 10, 12, 15, 20] as const;
export const DEFAULT_SPEED = 6;
const SPEED_KEY = 'bt-touchpad-speed';

/** The saved speed; one that is not offered (an older or edited value) is the default. */
export function savedSpeed(storage: KeyValueStorage): number {
  const speed = Number(storage.get(SPEED_KEY));
  return (TOUCHPAD_SPEEDS as readonly number[]).includes(speed) ? speed : DEFAULT_SPEED;
}

export function saveSpeed(storage: KeyValueStorage, speed: number): void {
  storage.set(SPEED_KEY, String(speed));
}

/** The strip along the right edge that scrolls instead of moving. */
export const SCROLL_ZONE_PX = 48;
/** A finger moved this far in the scroll zone, or with two fingers, is one wheel step. */
export const SCROLL_STEP_PX = 14;
/** A touch shorter and stiller than this is a tap: a left click. */
export const TAP_MS = 250;
export const TAP_PX = 10;
/** A report moves at most this far on each axis (a signed byte). */
const MAX_DELTA = 127;

/**
 * One touch on the touchpad, from down to up (legacy `setupBtTouchpad`): a move is the pointer's
 * travel times the speed; in the scroll zone, or with a second finger, it scrolls instead; a
 * short still touch is a tap. It only computes: {@link MouseStream} sends.
 */
export class TouchGesture {
  private lastX: number;
  private lastY: number;
  private travelled = 0;
  private scrolled = 0;

  constructor(
    x: number,
    y: number,
    private readonly startedAt: number,
    private readonly scrolls: boolean,
  ) {
    this.lastX = x;
    this.lastY = y;
  }

  /**
   * The pointer moved to (x, y): the move to send, or the wheel steps (up is positive), or
   * nothing yet.
   */
  move(
    x: number,
    y: number,
    speed: number,
    fingers = 1,
  ): { dx: number; dy: number } | { wheel: number } | null {
    const dx = x - this.lastX;
    const dy = y - this.lastY;
    this.lastX = x;
    this.lastY = y;
    this.travelled += Math.hypot(dx, dy);
    if (this.scrolls || fingers > 1) {
      this.scrolled += dy;
      const steps = Math.trunc(this.scrolled / SCROLL_STEP_PX);
      if (steps === 0) return null;
      this.scrolled -= steps * SCROLL_STEP_PX;
      // A finger drawn down scrolls down, as a scroll bar drawn down (and the legacy page).
      return { wheel: -steps };
    }
    const moved = { dx: Math.round(dx * speed), dy: Math.round(dy * speed) };
    return moved.dx === 0 && moved.dy === 0 ? null : moved;
  }

  /** The touch ended: whether it was a tap. */
  tapped(endedAt: number): boolean {
    return endedAt - this.startedAt < TAP_MS && this.travelled < TAP_PX;
  }
}

/** A wheel's notch, in pixels: a mouse sends it in one event, a trackpad in many small ones. */
export const WHEEL_NOTCH_PX = 100;
/** `WheelEvent.deltaMode`'s lines and pages, in pixels: about three lines to a notch. */
const WHEEL_LINE_PX = WHEEL_NOTCH_PX / 3;
const WHEEL_PAGE_PX = WHEEL_NOTCH_PX * 8;

/**
 * Turns wheel events into wheel steps, one per notch's worth of travel, so that a trackpad's or a
 * smooth wheel's many small events do not each send a whole step. Down is negative.
 */
export class WheelSteps {
  private travelled = 0;

  add({ deltaY, deltaMode }: Pick<WheelEvent, 'deltaY' | 'deltaMode'>): number {
    const scale = deltaMode === 2 ? WHEEL_PAGE_PX : deltaMode === 1 ? WHEEL_LINE_PX : 1;
    this.travelled += deltaY * scale;
    const steps = Math.trunc(this.travelled / WHEEL_NOTCH_PX);
    this.travelled -= steps * WHEEL_NOTCH_PX;
    return steps === 0 ? 0 : -steps;
  }
}

/**
 * The mouse reports on their way to the Hub, one at a time: moves and scrolls made while one is
 * on its way are added up, so a fast finger sends fewer, larger reports instead of a queue that
 * lags behind it. A move larger than a report holds goes out in several, in order. A click waits
 * for the moves before it.
 */
export class MouseStream {
  private readonly queue: BtMouseReport[] = [];
  private sending = false;
  /** A failure is said once, until a report goes out again. */
  private failing = false;

  constructor(
    private readonly send: (report: BtMouseReport) => Promise<void>,
    private readonly onerror: (error: unknown) => void,
  ) {}

  move(dx: number, dy: number): void {
    this.add({ dx, dy, wheel: 0 });
  }

  scroll(wheel: number): void {
    this.add({ dx: 0, dy: 0, wheel });
  }

  click(button: BtMouseButton): void {
    this.queue.push({ click: button });
    void this.pump();
  }

  private add(report: { dx: number; dy: number; wheel: number }): void {
    const last = this.queue.at(-1);
    if (last && !('click' in last)) {
      this.queue[this.queue.length - 1] = {
        dx: last.dx + report.dx,
        dy: last.dy + report.dy,
        wheel: last.wheel + report.wheel,
      };
    } else {
      this.queue.push(report);
    }
    void this.pump();
  }

  /** The next report, at most one report's worth; what is left of a move stays first. */
  private take(): BtMouseReport | undefined {
    const next = this.queue.shift();
    if (!next || 'click' in next) return next;
    const part = {
      dx: clamp(next.dx),
      dy: clamp(next.dy),
      wheel: clamp(next.wheel),
    };
    const rest = { dx: next.dx - part.dx, dy: next.dy - part.dy, wheel: next.wheel - part.wheel };
    if (rest.dx || rest.dy || rest.wheel) this.queue.unshift(rest);
    return part;
  }

  private async pump(): Promise<void> {
    if (this.sending) return;
    this.sending = true;
    try {
      for (let report = this.take(); report; report = this.take()) {
        try {
          await this.send(report);
          this.failing = false;
        } catch (error) {
          // What is still waiting would fail the same way: it is dropped, not sent late.
          this.queue.length = 0;
          if (!this.failing) this.onerror(error);
          this.failing = true;
        }
      }
    } finally {
      this.sending = false;
    }
  }
}

const clamp = (value: number) => Math.max(-MAX_DELTA, Math.min(MAX_DELTA, value));
