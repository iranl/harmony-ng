import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import type { ButtonEvent } from '../../../lib/services/types';
import { LivePress, physicalKey, PRESS_TIMEOUT_MS, RELEASE_HOLD_MS } from './live-press.svelte';

let seq = 0;
function rf(button: string, action: string, slot = 1, source = 'remote_rf'): ButtonEvent {
  return {
    type: 'button',
    seq: ++seq,
    ts: 1,
    slot,
    button,
    action: action as ButtonEvent['action'],
    source,
  };
}

const ids = ['VolumeUp', 'VolumeMute', 'DirectionUp'];

describe('physicalKey', () => {
  it("names the picture's key for a press on this slot, whatever the case", () => {
    expect(physicalKey(rf('volumeup', 'press'), 1, ids)).toBe('VolumeUp');
  });

  it("keeps the Hub's name for a key the picture does not draw", () => {
    expect(physicalKey(rf('Sound', 'press'), 1, ids)).toBe('Sound');
  });

  it("ignores another slot's keys and the commands clients send", () => {
    expect(physicalKey(rf('VolumeUp', 'press', 2), 1, ids)).toBeNull();
    expect(physicalKey(rf('VolumeUp', 'press', 1, 'api'), 1, ids)).toBeNull();
    expect(physicalKey({ ...rf('VolumeUp', 'press'), slot: undefined }, 1, ids)).toBeNull();
    expect(physicalKey(rf('VolumeUp', 'press'), undefined, ids)).toBeNull();
    expect(physicalKey(null, 1, ids)).toBeNull();
  });
});

describe('LivePress', () => {
  beforeEach(() => vi.useFakeTimers());
  afterEach(() => vi.useRealTimers());

  it('lights a key while it is down and a moment after its release', () => {
    const live = new LivePress();
    expect(live.take(rf('VolumeUp', 'press'), 1, ids)).toBe('VolumeUp');
    expect(live.pressed).toBe('VolumeUp');
    vi.advanceTimersByTime(2000);
    expect(live.pressed).toBe('VolumeUp');

    expect(live.take(rf('VolumeUp', 'release'), 1, ids)).toBeNull();
    expect(live.pressed).toBe('VolumeUp');
    vi.advanceTimersByTime(RELEASE_HOLD_MS);
    expect(live.pressed).toBeNull();
    expect(live.last).toBe('VolumeUp');
  });

  it('goes dark when a release never comes', () => {
    const live = new LivePress();
    live.take(rf('VolumeUp', 'press'), 1, ids);
    vi.advanceTimersByTime(PRESS_TIMEOUT_MS);
    expect(live.pressed).toBeNull();
  });

  it('blinks for a tap the Hub told apart', () => {
    const live = new LivePress();
    expect(live.take(rf('VolumeMute', 'tap'), 1, ids)).toBe('VolumeMute');
    vi.advanceTimersByTime(RELEASE_HOLD_MS);
    expect(live.pressed).toBeNull();
  });

  it("does not darken a newer key on an older key's release", () => {
    const live = new LivePress();
    live.take(rf('VolumeUp', 'press'), 1, ids);
    live.take(rf('DirectionUp', 'press'), 1, ids);
    live.take(rf('VolumeUp', 'release'), 1, ids);
    vi.advanceTimersByTime(RELEASE_HOLD_MS);
    expect(live.pressed).toBe('DirectionUp');
    // ...and its timer still runs: a lost release does not leave it lit.
    vi.advanceTimersByTime(PRESS_TIMEOUT_MS);
    expect(live.pressed).toBeNull();
  });

  it('skips the event it was opened with and an event it has already taken', () => {
    const before = rf('VolumeUp', 'press');
    const live = new LivePress(before);
    expect(live.take(before, 1, ids)).toBeNull();
    expect(live.pressed).toBeNull();
    const next = rf('VolumeMute', 'press');
    expect(live.take(next, 1, ids)).toBe('VolumeMute');
    expect(live.take(next, 1, ids)).toBeNull();
  });

  it('forgets the keys on reset', () => {
    const live = new LivePress();
    live.take(rf('VolumeUp', 'press'), 1, ids);
    live.reset();
    expect(live.pressed).toBeNull();
    expect(live.last).toBeNull();
  });
});
