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

  it('sends a short press of a repeating key as one tap, when it is let go', async () => {
    const { sent, press } = setup(true);

    press.press();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS - 1);
    expect(sent).toEqual([]);
    press.release();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS * 2);

    expect(sent).toEqual(['tap']);
  });

  it('presses a repeating key held past the delay, holds it every beat, and lets it go', async () => {
    const { sent, press } = setup(true);

    press.press();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
    expect(sent).toEqual(['press']);
    await vi.advanceTimersByTimeAsync(2 * HOLD_BEAT_MS);
    expect(sent).toEqual(['press', 'hold', 'hold']);

    press.release();
    await vi.advanceTimersByTimeAsync(HOLD_BEAT_MS * 3);
    expect(sent).toEqual(['press', 'hold', 'hold', 'release']);
  });

  it('drops a short press that slides off, and lets a held one go', async () => {
    const { sent, press } = setup(true);

    press.press();
    press.cancel();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS * 2);
    expect(sent).toEqual([]);

    press.press();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
    press.cancel();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS * 2);
    expect(sent).toEqual(['press', 'release']);
  });

  it('sends the release of a held key at once when the page closes, ahead of any answer', async () => {
    const sent: KeyAction[] = [];
    const press = new KeyPress((action) => {
      sent.push(action);
      return new Promise<void>(() => undefined);
    }, true);

    press.press();
    press.leave();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
    expect(sent).toEqual([]);

    press.press();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
    press.leave();
    await vi.advanceTimersByTimeAsync(HOLD_BEAT_MS * 2);

    // The press is still unanswered, and so is everything queued behind it.
    expect(sent).toEqual(['press', 'release']);
  });

  it('never sends a press still queued once the page let its key go', async () => {
    const answers: (() => void)[] = [];
    const sent: KeyAction[] = [];
    const press = new KeyPress((action) => {
      sent.push(action);
      return new Promise<void>((resolve) => answers.push(resolve));
    }, true);

    // A tap still unanswered, then the key held: its press waits behind the tap.
    press.press();
    press.release();
    press.press();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + HOLD_BEAT_MS);
    press.leave();
    answers.shift()!();
    await vi.advanceTimersByTimeAsync(HOLD_BEAT_MS * 2);

    expect(sent).toEqual(['tap', 'release']);
  });

  describe('once the page let a held key go', () => {
    /** A key whose sends wait to be answered; `drain()` answers them one by one. */
    function slow() {
      const answers: (() => void)[] = [];
      const sent: KeyAction[] = [];
      const press = new KeyPress((action) => {
        sent.push(action);
        return new Promise<void>((resolve) => answers.push(resolve));
      }, true);
      const drain = async () => {
        while (answers.length > 0) {
          answers.shift()!();
          await vi.advanceTimersByTimeAsync(0);
        }
      };
      return { sent, press, drain };
    }

    it('still sends the release of an earlier hold, let go as usual', async () => {
      const { sent, press, drain } = slow();

      press.press();
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
      press.release();
      press.press();
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
      press.leave();
      await drain();

      // The first press, the release of the page, then the first hold's own release.
      expect(sent).toEqual(['press', 'release', 'release']);
    });

    it('still sends a tap that waited', async () => {
      const { sent, press, drain } = slow();

      press.press();
      press.release();
      press.press();
      press.release();
      press.press();
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
      press.leave();
      await drain();

      expect(sent).toEqual(['tap', 'release', 'tap']);
    });

    it('keeps every hold it ended dropped, when the page goes away again', async () => {
      const { sent, press, drain } = slow();

      press.press();
      press.release();
      // Hold A, ended by the page, then hold B, ended again before the delay, then hold C.
      for (const wait of [REPEAT_DELAY_MS + HOLD_BEAT_MS, REPEAT_DELAY_MS - 1, REPEAT_DELAY_MS]) {
        press.press();
        await vi.advanceTimersByTimeAsync(wait);
        press.leave();
      }
      await drain();

      // The tap, then A's and C's releases: no press or hold of theirs after them.
      expect(sent).toEqual(['tap', 'release', 'release']);
    });

    it('drops only the press and holds of the hold it ended', async () => {
      const { sent, press, drain } = slow();

      press.press();
      press.release();
      press.press();
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + HOLD_BEAT_MS);
      press.release();
      press.press();
      await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + HOLD_BEAT_MS);
      press.leave();
      await drain();

      // The hold let go as usual goes whole; the one the page ended sends its release alone.
      expect(sent).toEqual(['tap', 'release', 'press', 'hold', 'release']);
    });
  });

  it('keeps press and release in order and skips beats while a hold is on its way', async () => {
    const answers: (() => void)[] = [];
    const sent: KeyAction[] = [];
    const press = new KeyPress((action) => {
      sent.push(action);
      return new Promise<void>((resolve) => answers.push(resolve));
    }, true);
    const answer = async () => {
      answers.shift()!();
      await vi.advanceTimersByTimeAsync(0);
    };

    press.press();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS);
    press.release();
    press.press();
    await vi.advanceTimersByTimeAsync(REPEAT_DELAY_MS + 5 * HOLD_BEAT_MS);
    // The first press has not been answered: nothing else left yet.
    expect(sent).toEqual(['press']);

    await answer();
    expect(sent).toEqual(['press', 'release']);
    await answer();
    await answer();
    // One hold was queued behind them; the beats meanwhile were skipped.
    expect(sent).toEqual(['press', 'release', 'press', 'hold']);
    await answer();
    expect(sent).toEqual(['press', 'release', 'press', 'hold']);
  });
});
