import { describe, expect, it } from 'vitest';
import type { Device } from '../../lib/services/types';
import {
  clampDoublePressMs,
  clampLongPressMs,
  effectiveHoldBehavior,
  matchingTimingPreset,
} from './hold-behavior';

const irTv = {
  id: '1',
  name: 'TV',
  type: 'Television',
  inputs: [{ name: 'HDMI 1', command: 'CustomGamePort' }],
  commands: [],
} as unknown as Device;

const tcpAvr = {
  id: '2',
  name: 'Denon',
  type: 'TCP',
  commands: [],
} as unknown as Device;

describe('hold-behavior helpers', () => {
  it('matches timing presets and clamps bounds', () => {
    expect(matchingTimingPreset(350, 200)).toBe('fast');
    expect(matchingTimingPreset(500, 280)).toBe('standard');
    expect(matchingTimingPreset(800, 400)).toBe('deliberate');
    expect(matchingTimingPreset(650, 280)).toBe('custom');
    expect(clampLongPressMs(50)).toBe(200);
    expect(clampLongPressMs(5000)).toBe(2000);
    expect(clampDoublePressMs(10)).toBe(150);
    expect(clampDoublePressMs(9999)).toBe(800);
  });

  it('resolves explicit commandClass overrides first', () => {
    expect(effectiveHoldBehavior(tcpAvr, { name: 'VolumeUp', commandClass: 'repeatable' })).toEqual(
      { mode: 'repeatable', repeats: true },
    );
    expect(effectiveHoldBehavior(irTv, { name: 'VolumeUp', commandClass: 'fire_once' })).toEqual({
      mode: 'fire_once',
      repeats: false,
    });
  });

  it('mirrors auto heuristics for IR, TCP, macros, power/mute, and device inputs', () => {
    expect(effectiveHoldBehavior(irTv, { name: 'VolumeUp' })).toEqual({
      mode: 'auto',
      repeats: true,
    });
    expect(effectiveHoldBehavior(irTv, { name: 'PowerToggle' })).toEqual({
      mode: 'auto',
      repeats: false,
    });
    expect(effectiveHoldBehavior(irTv, { name: 'InputHdmi2' })).toEqual({
      mode: 'auto',
      repeats: false,
    });
    expect(effectiveHoldBehavior(irTv, { name: 'CustomGamePort' })).toEqual({
      mode: 'auto',
      repeats: false,
    });
    expect(effectiveHoldBehavior(tcpAvr, { name: 'VolumeUp' })).toEqual({
      mode: 'auto',
      repeats: false,
    });
    expect(
      effectiveHoldBehavior(irTv, { name: 'EveningMacro', macroSteps: [{ type: 'delay' }] }),
    ).toEqual({
      mode: 'auto',
      repeats: false,
    });
  });
});
