import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { KeyDrag } from './key-drag.svelte';
import type { Slot } from './web-edit';

const from: Slot = { kind: 'slot', section: 0, slot: 0 };

describe('KeyDrag', () => {
  let drag: KeyDrag;
  let key: HTMLButtonElement;
  let frame: FrameRequestCallback | undefined;
  let time = 0;
  const clicked = vi.fn();
  const scrollBy = vi.fn();
  const scrolled = () => scrollBy.mock.calls.reduce((sum, [by]) => sum + by.top, 0);

  const point = (type: string, y: number, target: EventTarget = window, x = 100) =>
    target.dispatchEvent(
      new PointerEvent(type, {
        bubbles: true,
        clientX: x,
        clientY: y,
        pointerId: 1,
        isPrimary: true,
      }),
    );
  /** Lifts the key with the mouse, which moves sideways. */
  const lift = (y: number) => {
    point('pointerdown', y, key);
    point('pointermove', y, window, 120);
    expect(drag.dragged).not.toBeNull();
  };
  const frames = (count: number, ms: number) => {
    for (let i = 0; i < count; i++) frame?.((time += ms));
  };
  const escape = () => window.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }));

  beforeEach(() => {
    vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] });
    vi.stubGlobal('innerHeight', 800);
    vi.stubGlobal('scrollBy', scrollBy);
    vi.stubGlobal('requestAnimationFrame', (next: FrameRequestCallback) => ((frame = next), 1));
    vi.stubGlobal('cancelAnimationFrame', () => (frame = undefined));
    document.elementFromPoint = () => null;
    drag = new KeyDrag(vi.fn());
    key = document.body.appendChild(document.createElement('button'));
    key.onpointerdown = (event) => drag.press(event, from);
    key.onclick = clicked;
  });

  afterEach(() => {
    drag.cancel();
    key.remove();
    vi.runAllTimers();
    vi.useRealTimers();
    vi.unstubAllGlobals();
    vi.clearAllMocks();
    Reflect.deleteProperty(document, 'elementFromPoint');
  });

  it.each([60, 120, 240])('scrolls as fast on a screen of %i Hz', (rate) => {
    lift(400);
    point('pointermove', 790);
    frames(rate + 1, 1000 / rate);
    expect(scrolled()).toBeGreaterThan(690);
    expect(scrolled()).toBeLessThan(750);
  });

  it('does not jump after a long frame', () => {
    lift(400);
    point('pointermove', 10);
    frames(1, 16);
    frames(1, 2000);
    expect(scrolled()).toBeLessThan(0);
    expect(scrolled()).toBeGreaterThan(-60);
  });

  it.each([
    ['bottom', 760, 1],
    ['top', 40, -1],
  ])('scrolls from the %s only once the key goes towards it', (_edge, y, way) => {
    lift(y);
    frames(10, 16);
    point('pointermove', y - way * 30, window, 200);
    frames(10, 16);
    expect(scrollBy).not.toHaveBeenCalled();

    point('pointermove', y + way * 20, window, 200);
    frames(10, 16);
    expect(Math.sign(scrolled())).toBe(way);
  });

  it('leaves out the click of the press that Escape ended', () => {
    lift(400);
    escape();
    expect(drag.dragged).toBeNull();
    point('pointerup', 400);
    key.click();
    expect(clicked).not.toHaveBeenCalled();
  });

  it.each(['pointercancel', 'nothing'])(
    'keeps the click of the next press when %s follows Escape',
    (end) => {
      lift(400);
      escape();
      if (end !== 'nothing') point(end, 400);
      point('pointerdown', 400, key);
      point('pointerup', 400);
      key.click();
      expect(clicked).toHaveBeenCalledOnce();
    },
  );
});
