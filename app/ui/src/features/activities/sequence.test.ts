import { describe, expect, it } from 'vitest';
import type { ActivityStep } from '../../lib/services/types';
import {
  activityDeviceIds,
  commandStep,
  delayStep,
  readSequence,
  stepKind,
  stepUsesCommand,
  switchedStep,
  withCommand,
} from './sequence';

describe('stepKind', () => {
  it.each<[ActivityStep, string]>([
    [commandStep('2', 'PowerOn'), 'command'],
    [{ type: 'IRCommand', deviceId: '2', command: 'PowerOn' }, 'command'],
    [{ type: 'BTCommand', deviceId: '0', command: 'HID:KEY_HOME' }, 'command'],
    [delayStep(500), 'delay'],
    // A step with a delay and no command is a delay, whatever its type says (config_sanitize.c).
    [{ type: 'Command', delay: 800 }, 'delay'],
    [switchedStep(), 'switched'],
    [{ type: 'ActivitySwitched' }, 'switched'],
    [{ type: 'Command', deviceId: '0', command: 'switched' }, 'switched'],
    [{ type: 'If', then: [], else: [] }, 'if'],
  ])('reads %j as a %s step', (step, kind) => {
    expect(stepKind(step)).toBe(kind);
  });
});

describe('readSequence', () => {
  it('reads the old text lines as the Hub does, keeping delays and holds', () => {
    const text = [
      'IRCommand|2|PowerOn',
      'Delay|1500',
      'Delay|0|2500',
      'Delay|0|Wait|3500',
      'Command|3|InputHdmi1|400|2000',
      'BTCommand|4|HID:KEY_HOME|250',
      'Switched',
      'IRCommand|0|Switched',
      'Delay',
    ].join('\r\n');

    expect(readSequence(text)).toEqual([
      { type: 'Command', deviceId: '2', command: 'PowerOn' },
      { type: 'Delay', deviceId: '0', command: '', delay: 1500 },
      { type: 'Delay', deviceId: '0', command: '', delay: 2500 },
      { type: 'Delay', deviceId: '0', command: '', delay: 3500 },
      { type: 'Command', deviceId: '3', command: 'InputHdmi1', delay: 400, hold: 2000 },
      { type: 'BTCommand', deviceId: '4', command: 'HID:KEY_HOME', delay: 250 },
      { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 },
      { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 },
      { type: 'Delay', deviceId: '0', command: '', delay: 1000 },
    ]);
  });

  it('copies a list of steps with every field it has, known or not', () => {
    const stored: ActivityStep[] = [
      {
        type: 'Command',
        deviceId: '2',
        command: 'PowerOn',
        commandId: 'c7',
        transport: 'ir',
        delay: 300,
        hold: 1200,
        complete: 'verified',
        verify: { condition: 'on', timeout_ms: 15000 },
      },
    ];

    const steps = readSequence(stored);

    expect(steps).toEqual(stored);
    expect(steps[0]).not.toBe(stored[0]);
  });

  it('reads nothing from an absent sequence', () => {
    expect(readSequence(undefined)).toEqual([]);
    expect(readSequence(null)).toEqual([]);
    expect(readSequence('')).toEqual([]);
  });
});

describe('withCommand', () => {
  it('drops what pointed at the old command and keeps the rest of the step', () => {
    const step: ActivityStep = {
      type: 'Command',
      deviceId: '3',
      command: 'InputHdmi1',
      commandId: 'c1',
      transport: 'plugin',
      plugin: 'tv',
      delay: 400,
      hold: 1500,
      on_fail: 'retry',
    };

    expect(withCommand(step, '3', 'InputHdmi2')).toEqual({
      type: 'Command',
      deviceId: '3',
      command: 'InputHdmi2',
      delay: 400,
      hold: 1500,
      on_fail: 'retry',
    });
  });

  it('keeps a fixed value for the same command and drops it for another', () => {
    // docs/API.md 12.4: a step on a Home Assistant slider or select carries its value
    const step: ActivityStep = {
      type: 'Command',
      deviceId: '3',
      command: 'Input',
      value: 'HDMI 2',
    };
    expect(readSequence([step])).toEqual([step]);
    expect(withCommand(step, '3', 'Input')).toEqual(step);
    expect(withCommand(step, '3', 'Volume')).not.toHaveProperty('value');
    expect(withCommand(step, '4', 'Input')).not.toHaveProperty('value');
  });

  it('keeps a verified step for the same command, and drops its condition for another', () => {
    const step: ActivityStep = {
      ...commandStep('3', 'InputHdmi1'),
      complete: 'verified',
      verify: { condition: 'input=HDMI 1', timeout_ms: 5000 },
      on_fail: 'retry',
    };

    expect(withCommand(step, '3', 'InputHdmi1')).toEqual(step);
    expect(withCommand(step, '3', 'InputHdmi2')).toEqual({
      ...commandStep('3', 'InputHdmi2'),
      on_fail: 'retry',
    });
  });

  it('turns a raw Bluetooth step into a device command step, and back', () => {
    const raw: ActivityStep = { type: 'BTCommand', deviceId: '4', command: 'HID:KEY_HOME' };

    expect(withCommand(raw, '4', 'Home').type).toBe('Command');
    expect(withCommand(commandStep('4', 'Home'), '4', 'BT:CONNECT').type).toBe('BTCommand');
  });

  it('drops the hold of a step that becomes a raw Bluetooth code, which has none', () => {
    const held: ActivityStep = { ...commandStep('4', 'Home'), hold: 2000 };

    expect(withCommand(held, '4', 'HID:KEY_HOME')).not.toHaveProperty('hold');
  });
});

describe('stepUsesCommand', () => {
  it('matches a command step of the device, letter case aside', () => {
    const step = commandStep('3', 'inputhdmi1');

    expect(stepUsesCommand(step, '3', ['InputHdmi1'])).toBe(true);
    expect(stepUsesCommand(step, '2', ['InputHdmi1'])).toBe(false);
    expect(stepUsesCommand(delayStep(), '0', [''])).toBe(false);
  });
});

describe('activityDeviceIds', () => {
  it('lists its devices, then those its start and stop steps name, once, without the Hub', () => {
    expect(
      activityDeviceIds({
        deviceIds: ['2', '1'],
        startSequence: [commandStep('3', 'PowerOn'), delayStep(), commandStep('1', 'Up')],
        stopSequence: 'Command|4|PowerOff|0\nCommand||Down|0\nSwitched|0|Switched|0',
      }),
    ).toEqual(['2', '1', '3', '4']);
  });

  it('reads only the sequences given, as the Hub, which counts the start steps only', () => {
    const activity = {
      deviceIds: ['2'],
      startSequence: [commandStep('3', 'PowerOn')],
      stopSequence: [commandStep('4', 'PowerOff')],
    };
    expect(activityDeviceIds(activity, ['startSequence'])).toEqual(['2', '3']);
  });
});

describe('activityDeviceIds', () => {
  it('has the devices the branches of an If step send to, not those of its condition', () => {
    const inner = { type: 'if', then: [commandStep('6', 'Play')], else: [delayStep()] };
    const activity = {
      deviceIds: ['1'],
      startSequence: [
        {
          type: 'If',
          when: { deviceId: '9', is: 'on' },
          then: [commandStep('5', 'Play')],
          else: [inner],
        },
      ],
      stopSequence: [],
    };
    expect(activityDeviceIds(activity)).toEqual(['1', '5', '6']);
  });
});
