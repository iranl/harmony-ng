import { describe, expect, it } from 'vitest';
import type { ActivityStep } from '../../lib/services/types';
import {
  commandStep,
  delayStep,
  moveItem,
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

describe('moveItem', () => {
  it('moves one item and leaves the list it was given as it was', () => {
    const list = ['a', 'b', 'c'];

    expect(moveItem(list, 2, 0)).toEqual(['c', 'a', 'b']);
    expect(moveItem(list, 0, 1)).toEqual(['b', 'a', 'c']);
    expect(list).toEqual(['a', 'b', 'c']);
  });

  it('changes nothing for a move off either end', () => {
    expect(moveItem(['a', 'b'], 0, -1)).toEqual(['a', 'b']);
    expect(moveItem(['a', 'b'], 1, 2)).toEqual(['a', 'b']);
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
