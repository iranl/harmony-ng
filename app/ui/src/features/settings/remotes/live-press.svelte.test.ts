import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import type { ButtonEvent } from '../../../lib/services/types';
import {
  BT_REMOTE,
  LivePress,
  physicalKey,
  PRESS_TIMEOUT_MS,
  RELEASE_HOLD_MS,
} from './live-press.svelte';

let seq = 0;
function rf(
  button: string,
  action: ButtonEvent['action'],
  slot = 1,
  source = 'remote_rf',
): ButtonEvent {
  return {
    type: 'button',
    seq: ++seq,
    ts: 1,
    slot,
    button,
    action,
    source,
  };
}

const ids = ['VolumeUp', 'VolumeMute', 'DirectionUp'];

describe('physicalKey', () => {
  it("names the picture's key for a press on this slot, whatever the case", () => {
    expect(physicalKey(rf('volumeup', 'press'), 1, ids)).toBe('VolumeUp');
  });

  it('ignores a name no picture draws, as a held on-screen button sends', () => {
    expect(physicalKey(rf('InputHdmi1', 'press'), 1, ids)).toBeNull();
    expect(physicalKey(rf('Unknown', 'press'), 1, ids)).toBeNull();
  });

  it("ignores an on-screen button whose command has a key's name", () => {
    expect(physicalKey({ ...rf('VolumeUp', 'press'), screenButton: 0 }, 1, ids)).toBeNull();
  });

  it("ignores another slot's keys and the commands clients send", () => {
    expect(physicalKey(rf('VolumeUp', 'press', 2), 1, ids)).toBeNull();
    expect(physicalKey(rf('VolumeUp', 'press', 1, 'api'), 1, ids)).toBeNull();
    expect(physicalKey({ ...rf('VolumeUp', 'press'), slot: undefined }, 1, ids)).toBeNull();
    expect(physicalKey(rf('VolumeUp', 'press'), undefined, ids)).toBeNull();
    const noSlot = { ...rf('VolumeUp', 'press'), slot: undefined };
    expect(physicalKey(noSlot, undefined, ids)).toBeNull();
    expect(physicalKey(null, 1, ids)).toBeNull();
  });
});

describe('physicalKey for the Bluetooth remote', () => {
  // hub_btstack posts its keys with source bt_remote and no slot (docs/API.md 5.3).
  const bt = (button: string, action: ButtonEvent['action'], source = BT_REMOTE): ButtonEvent => ({
    ...rf(button, action, 1, source),
    slot: undefined,
  });

  it('names its key, whatever the case', () => {
    expect(physicalKey(bt('PROFILE', 'press'), BT_REMOTE, ['profile', 'faves'])).toBe('profile');
  });

  it("ignores an RF slot's keys and the commands clients send", () => {
    expect(physicalKey(rf('profile', 'press'), BT_REMOTE, ['profile'])).toBeNull();
    expect(physicalKey(bt('profile', 'press', 'api'), BT_REMOTE, ['profile'])).toBeNull();
    expect(physicalKey(bt('VolumeUp', 'press'), 1, ids)).toBeNull();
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
  });

  it('goes dark on the release of a key the page no longer shows', () => {
    const live = new LivePress();
    live.take(rf('VolumeUp', 'press'), 1, ids);
    live.take(rf('VolumeUp', 'release'), 1, ['VolumeMute']);
    vi.advanceTimersByTime(RELEASE_HOLD_MS);
    expect(live.pressed).toBeNull();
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
});
