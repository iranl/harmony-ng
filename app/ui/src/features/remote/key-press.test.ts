import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import type { KeyAction } from '../../lib/services/devices';
import { HOLD_BEAT_MS, KeyPress, REPEAT_DELAY_MS } from './key-press';

function setup(repeats: boolean) {
  const sent: KeyAction[] = [];
  const send = vi.fn(async (action: KeyAction) => {
    sent.push(action);
  });
  return { sent, send, press: new KeyPress(send, repeats) };
}

describe('KeyPress', () => {
  beforeEach(() => {
    vi.useFakeTimers();
  });

  afterEach(() => {
    vi.useRealTimers();
  });

  it('fires a key that does not repeat once, when it is let go, however long it was held', async () => {
    const { sent, press } = setup(false);

    press.press();
    await vi.advanceTimersByTimeAsync(2000);
    expect(sent).toEqual([]);
    press.release();
    press.release();
    await vi.advanceTimersByTimeAsync(0);

    expect(sent).toEqual(['tap']);
  });

  it('sends nothing for a key that slides off before it is let go', async () => {
    const { sent, press } = setup(false);

    press.press();
    press.cancel();
    press.release();
    await vi.advanceTimersByTimeAsync(1000);

    expect(sent).toEqual([]);
  });

  it('presses a repeating key at once, holds it after the delay, and lets it go', async () => {
    const { sent, press } = setup(true);

    press.press();
    await vi.advanceTimersByTimeAsync(0);
    expect(sent).toEqual(['press']);
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS - 1);
    expect(sent).toEqual(['press']);
    await vi.advanceTimersByTimeAsync(1 + 2 * HOLD_BEAT_MS);
    expect(sent).toEqual(['press', 'hold', 'hold', 'hold']);

    press.release();
    await vi.advanceTimersByTimeAsync(HOLD_BEAT_MS * 3);
    expect(sent).toEqual(['press', 'hold', 'hold', 'hold', 'release']);
  });

  it('lets a repeating key go when it slides off', async () => {
    const { sent, press } = setup(true);

    press.press();
    press.cancel();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS * 2);

    expect(sent).toEqual(['press', 'release']);
  });

  it('keeps press and release in order and skips beats while a hold is on its way', async () => {
    const answers: (() => void)[] = [];
    const sent: KeyAction[] = [];
    const press = new KeyPress((action) => {
      sent.push(action);
      return new Promise<void>((resolve) => answers.push(resolve));
    }, true);

    press.press();
    press.release();
    press.press();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + 5 * HOLD_BEAT_MS);
    // The first press has not been answered: nothing else left yet.
    expect(sent).toEqual(['press']);

    answers.shift()!();
    await vi.advanceTimersByTimeAsync(0);
    expect(sent).toEqual(['press', 'release']);
    answers.shift()!();
    await vi.advanceTimersByTimeAsync(0);
    answers.shift()!();
    await vi.advanceTimersByTimeAsync(0);
    // One hold was queued behind them; the beats meanwhile were skipped.
    expect(sent).toEqual(['press', 'release', 'press', 'hold']);
    answers.shift()!();
    await vi.advanceTimersByTimeAsync(0);
    expect(sent).toEqual(['press', 'release', 'press', 'hold']);
  });
});
