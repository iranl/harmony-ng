import { on } from 'svelte/events';
import { samePlace, slotOf, type Slot } from './web-edit';

/** How far the mouse moves before a press is a drag; what a finger may move while it holds. */
const SLOP = 8;
/** How long a finger holds a key before it drags it: until then, it scrolls the page. */
const HOLD_MS = 300;
/** Near the top or the bottom of the window, a drag towards it scrolls the page. */
const EDGE = 120;
/** In px per ms, on any screen; a frame that comes late counts for no more than this. */
const SCROLL_SPEED = 0.72;
const LONGEST_FRAME_MS = 50;

/** A key off its slot, under the pointer. */
export interface Dragged {
  readonly from: Slot;
  /** The slot under it; null where there is none. */
  readonly over: Slot | null;
  /** Where it is in the window, and its size. */
  readonly left: number;
  readonly top: number;
  readonly width: number;
  readonly height: number;
}

/**
 * Dragging a key from a slot to another, below the arrows too (docs/BUTTON_EDITING_DESIGN.md 2.4), with the mouse
 * or a finger. A slot is known by its `data-place`. `drop` runs when the key is let go on a slot,
 * its own included; Escape, or letting go elsewhere, leaves it where it was.
 */
export class KeyDrag {
  dragged = $state.raw<Dragged | null>(null);
  /** Ends the press under way, dragging or not. */
  private stop: (() => void) | null = null;

  constructor(private readonly drop: (from: Slot, to: Slot) => void) {}

  /**
   * For what holds the keys: once a key is lifted, the finger moves it and not the page. The
   * browser asks only a listener that was there before the touch.
   */
  readonly keepFinger = (keys: HTMLElement): (() => void) =>
    on(keys, 'touchmove', (move) => this.dragged && move.preventDefault(), { passive: false });

  /** For `onpointerdown` of a key in a slot. */
  press(event: PointerEvent, from: Slot): void {
    if (event.button !== 0 || !event.isPrimary) return;
    this.cancel();
    const { clientX: startX, clientY: startY, pointerId } = event;
    const touch = event.pointerType === 'touch';
    const box = (event.currentTarget as HTMLElement).getBoundingClientRect();
    const listeners = new AbortController();
    let [x, y] = [startX, startY];
    let frame = 0;
    let last: number | undefined;

    const follow = () => {
      const { width, height } = box;
      const [left, top] = [box.left + x - startX, box.top + y - startY];
      const under = document.elementFromPoint(x, y)?.closest<HTMLElement>('[data-place]');
      const over = slotOf(under?.dataset.place);
      this.dragged = { from, over, left, top, width, height };
    };
    const scroll = (now: number) => {
      const edge = Math.min(EDGE, window.innerHeight / 4);
      // A key lifted near an edge may only be going to its neighbour.
      const up = y < Math.min(edge, startY - SLOP);
      const down = y > Math.max(window.innerHeight - edge, startY + SLOP);
      const by = Math.round(SCROLL_SPEED * Math.min(now - (last ?? now), LONGEST_FRAME_MS));
      last = now;
      if (by && (up || down)) {
        window.scrollBy({ top: up ? -by : by, behavior: 'instant' });
        follow();
      }
      frame = requestAnimationFrame(scroll);
    };
    const lift = () => {
      follow();
      frame = requestAnimationFrame(scroll);
    };
    const hold = touch ? setTimeout(lift, HOLD_MS) : undefined;
    this.stop = () => {
      clearTimeout(hold);
      cancelAnimationFrame(frame);
      listeners.abort();
      this.stop = this.dragged = null;
    };

    const listen = <K extends keyof WindowEventMap>(
      type: K,
      listener: (event: WindowEventMap[K]) => void,
      options?: AddEventListenerOptions,
    ) => window.addEventListener(type, listener, { signal: listeners.signal, ...options });
    listen('pointermove', (move) => {
      if (move.pointerId !== pointerId) return;
      ({ clientX: x, clientY: y } = move);
      if (this.dragged) follow();
      else if (Math.hypot(x - startX, y - startY) > SLOP) {
        if (touch) this.cancel();
        else lift();
      }
    });
    listen('pointerup', (up) => {
      if (up.pointerId !== pointerId) return;
      const { dragged } = this;
      this.cancel();
      if (!dragged) return;
      swallowClick();
      if (dragged.over) this.drop(from, dragged.over);
    });
    listen('pointercancel', () => this.cancel());
    listen('blur', () => this.cancel());
    listen(
      'keydown',
      (key) => {
        if (!this.dragged) return;
        key.preventDefault();
        key.stopPropagation();
        if (key.key !== 'Escape') return;
        this.cancel();
        swallowRelease();
      },
      { capture: true },
    );
  }

  /** Whether a slot is the one the key would be dropped on. */
  isOver(place: Slot): boolean {
    const { from, over } = this.dragged ?? {};
    return !!over && samePlace(over, place) && !samePlace(over, from ?? null);
  }

  cancel(): void {
    this.stop?.();
  }
}

/** After Escape the button is still down: leaves out the click of its release, if there is one. */
function swallowRelease(): void {
  const over = new AbortController();
  const end = ({ type }: Event) => {
    over.abort();
    if (type === 'pointerup') swallowClick();
  };
  for (const type of ['pointerup', 'pointercancel', 'pointerdown'])
    window.addEventListener(type, end, { capture: true, signal: over.signal });
}

/** Leaves out the click that follows the end of a drag: it is no press. */
function swallowClick(): void {
  const swallow = (event: MouseEvent) => {
    event.preventDefault();
    event.stopPropagation();
  };
  window.addEventListener('click', swallow, { capture: true, once: true });
  setTimeout(() => window.removeEventListener('click', swallow, { capture: true }));
}
