import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';
import type { Device } from '../../lib/services/types';
import {
  clampDoublePressMs,
  clampLongPressMs,
  effectiveHoldBehavior,
  FIRE_ONCE_NAMES,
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
  it('matches FIRE_ONCE_NAMES verbatim with payload/source/cmd_class.h', () => {
    const header = readFileSync(resolve('../../payload/source/cmd_class.h'), 'utf8');
    const block = header.match(/static const char \*const exact\[\] = \{([\s\S]*?)\};/);
    expect(block, 'exact[] array found in cmd_class.h').not.toBeNull();
    const names = [...block![1].matchAll(/"([^"]+)"/g)].map((m) => m[1].toLowerCase());
    expect(new Set(names)).toEqual(FIRE_ONCE_NAMES);
  });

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

  it('returns null when no device or command is given', () => {
    expect(effectiveHoldBehavior(null, { name: 'VolumeUp' })).toBeNull();
    expect(effectiveHoldBehavior(irTv, null)).toBeNull();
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
    expect(effectiveHoldBehavior(irTv, { name: 'VolumeMute' })).toEqual({
      mode: 'auto',
      repeats: true,
    });
    for (const name of [
      'PowerToggle',
      'AudioMute',
      'Subtitles',
      'Subtitle',
      'Caption',
      'ClosedCaption',
      'CC',
      'Eject',
      'Sleep',
      'InputHdmi2',
      'CustomGamePort',
    ]) {
      expect(effectiveHoldBehavior(irTv, { name }), name).toEqual({
        mode: 'auto',
        repeats: false,
      });
    }
    expect(effectiveHoldBehavior(irTv, { name: 'LampKey', keyCode: 'G:MQTT:toggle' })).toEqual({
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

  it('passes over an input without a command, which the input menu selects', () => {
    const menuTv = { ...irTv, inputs: [{ name: 'HDMI 2' }, ...irTv.inputs!] };
    expect(effectiveHoldBehavior(menuTv, { name: 'VolumeUp' })?.repeats).toBe(true);
    expect(effectiveHoldBehavior(menuTv, { name: 'CustomGamePort' })?.repeats).toBe(false);
  });

  it('keeps Home Assistant commands and MQTT-named plugins repeatable on auto', () => {
    const haDev = { id: '3', name: 'HA Light', type: 'HomeAssistant', commands: [] } as Device;
    expect(effectiveHoldBehavior(haDev, { name: 'BrightnessUp' })).toEqual({
      mode: 'auto',
      repeats: true,
    });
    const combined = {
      id: '4',
      name: 'Combined',
      type: 'Combined',
      transports: ['ha', 'ir'],
      commands: [],
    } as Device;
    expect(effectiveHoldBehavior(combined, { name: 'Mute', transport: 'ha' })).toEqual({
      mode: 'auto',
      repeats: true,
    });
    const mqttPlugin = {
      id: '5',
      name: 'Plugin',
      type: 'plugin:custom-mqtt',
      plugin: 'custom-mqtt',
      manufacturer: 'MQTT Bridge',
      commands: [],
    } as Device;
    expect(effectiveHoldBehavior(mqttPlugin, { name: 'VolumeUp' })).toEqual({
      mode: 'auto',
      repeats: true,
    });
  });
});
