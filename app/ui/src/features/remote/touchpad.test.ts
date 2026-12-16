import { describe, expect, it, vi } from 'vitest';
import type { BtMouseReport } from '../../lib/services/bluetooth';
import { memoryStore } from '../../test/memory-storage';
import {
  DEFAULT_SPEED,
  MouseStream,
  SCROLL_STEP_PX,
  saveSpeed,
  savedSpeed,
  TouchGesture,
  WHEEL_NOTCH_PX,
  WheelSteps,
} from './touchpad';

describe('TouchGesture', () => {
  it('moves by the travel times the speed, rounded', () => {
    const gesture = new TouchGesture(100, 100, 0, false);
    expect(gesture.move(103, 98, 6)).toEqual({ dx: 18, dy: -12 });
    expect(gesture.move(103.04, 98, 6)).toBeNull();
    expect(gesture.move(104, 99, 2.5)).toEqual({ dx: 2, dy: 3 });
  });

  it('scrolls in the scroll zone, one wheel step per stretch, a finger drawn down scrolling down', () => {
    const gesture = new TouchGesture(300, 100, 0, true);
    expect(gesture.move(300, 100 + SCROLL_STEP_PX - 1, 6)).toBeNull();
    expect(gesture.move(300, 100 + SCROLL_STEP_PX, 6)).toEqual({ wheel: -1 });
    expect(gesture.move(300, 100 + SCROLL_STEP_PX * 3 + 2, 6)).toEqual({ wheel: -2 });
    expect(gesture.move(300, 100, 6)).toEqual({ wheel: 3 });
  });

  it('scrolls with two fingers anywhere', () => {
    const gesture = new TouchGesture(50, 100, 0, false);
    expect(gesture.move(60, 100 - SCROLL_STEP_PX, 6, 2)).toEqual({ wheel: 1 });
  });

  it('takes a short, still touch for a tap, and not a long or moving one', () => {
    expect(new TouchGesture(0, 0, 1000, false).tapped(1200)).toBe(true);
    expect(new TouchGesture(0, 0, 1000, false).tapped(1250)).toBe(false);
    const moved = new TouchGesture(0, 0, 1000, false);
    moved.move(6, 8, 6);
    expect(moved.tapped(1100)).toBe(false);
  });
});

describe('WheelSteps', () => {
  it('sends a step per notch of travel, down negative, and keeps the rest', () => {
    const wheel = new WheelSteps();
    expect(wheel.add({ deltaY: 40, deltaMode: 0 })).toBe(0);
    expect(wheel.add({ deltaY: 70, deltaMode: 0 })).toBe(-1);
    expect(wheel.add({ deltaY: -WHEEL_NOTCH_PX * 2 - 10, deltaMode: 0 })).toBe(2);
  });

  it('reads lines and pages as pixels', () => {
    expect(new WheelSteps().add({ deltaY: 3, deltaMode: 1 })).toBe(-1);
    expect(new WheelSteps().add({ deltaY: -1, deltaMode: 2 })).toBe(8);
  });
});

describe('MouseStream', () => {
  /** A stream whose sends wait until the test answers them, oldest first. */
  function stream() {
    const sent: BtMouseReport[] = [];
    const answers: { resolve: () => void; reject: (error: unknown) => void }[] = [];
    const onerror = vi.fn();
    const mouse = new MouseStream(
      (report) =>
        new Promise<void>((resolve, reject) => {
          sent.push(report);
          answers.push({ resolve, reject });
        }),
      onerror,
    );
    const answer = async (error?: unknown) => {
      const next = answers.shift()!;
      if (error === undefined) next.resolve();
      else next.reject(error);
      await vi.waitFor(() => Promise.resolve());
    };
    return { mouse, sent, answer, onerror };
  }

  it('adds up the moves made while one is on its way', async () => {
    const { mouse, sent, answer } = stream();

    mouse.move(5, 5);
    mouse.move(10, -2);
    mouse.move(1, 1);
    mouse.scroll(1);
    expect(sent).toEqual([{ dx: 5, dy: 5, wheel: 0 }]);

    await answer();
    expect(sent.at(-1)).toEqual({ dx: 11, dy: -1, wheel: 1 });
    await answer();
    expect(sent).toHaveLength(2);
  });

  it('splits a move larger than a report into several, in order', async () => {
    const { mouse, sent, answer } = stream();

    mouse.move(300, -130);
    await answer();
    await answer();
    await answer();

    expect(sent).toEqual([
      { dx: 127, dy: -127, wheel: 0 },
      { dx: 127, dy: -3, wheel: 0 },
      { dx: 46, dy: 0, wheel: 0 },
    ]);
  });

  it('finishes a split move before the click queued after it', async () => {
    const { mouse, sent, answer } = stream();

    mouse.move(1, 0);
    mouse.move(300, 0);
    mouse.click('left');
    for (let index = 0; index < 5; index++) await answer();

    expect(sent).toEqual([
      { dx: 1, dy: 0, wheel: 0 },
      { dx: 127, dy: 0, wheel: 0 },
      { dx: 127, dy: 0, wheel: 0 },
      { dx: 46, dy: 0, wheel: 0 },
      { click: 'left' },
    ]);
  });

  it('sends a click after the moves before it, and does not add later moves to them', async () => {
    const { mouse, sent, answer } = stream();

    mouse.move(1, 0);
    mouse.move(2, 0);
    mouse.click('left');
    mouse.move(4, 0);
    await answer();
    await answer();
    await answer();

    expect(sent).toEqual([
      { dx: 1, dy: 0, wheel: 0 },
      { dx: 2, dy: 0, wheel: 0 },
      { click: 'left' },
      { dx: 4, dy: 0, wheel: 0 },
    ]);
  });

  it('drops what waits after a failure and says it once, until a report goes out', async () => {
    const { mouse, sent, answer, onerror } = stream();
    const refused = new Error('Bluetooth stack not running');

    mouse.move(1, 1);
    mouse.click('right');
    await answer(refused);
    expect(sent).toHaveLength(1);
    expect(onerror).toHaveBeenCalledWith(refused);

    mouse.move(2, 2);
    await answer(refused);
    expect(onerror).toHaveBeenCalledTimes(1);

    mouse.move(3, 3);
    await answer();
    mouse.move(4, 4);
    await answer(refused);
    expect(onerror).toHaveBeenCalledTimes(2);
  });
});

describe('touchpad speed', () => {
  it('keeps the speed, and reads an unknown one as the default', () => {
    const storage = memoryStore();
    expect(savedSpeed(storage)).toBe(DEFAULT_SPEED);

    saveSpeed(storage, 12);
    expect(savedSpeed(storage)).toBe(12);

    storage.set('bt-touchpad-speed', '7');
    expect(savedSpeed(storage)).toBe(DEFAULT_SPEED);
    storage.set('bt-touchpad-speed', 'fast');
    expect(savedSpeed(storage)).toBe(DEFAULT_SPEED);
  });
});
