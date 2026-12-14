import { describe, expect, it } from 'vitest';
import type { Device } from '../../lib/services/types';
import { commandFields, commandForm, commandProblem, irProtocol, testPress } from './command-form';

const PRONTO = '0000 006D 0000 0002 0010 0020';
const tv: Device = { id: '1', name: 'TV', type: 'IR', commands: [] };

describe('irProtocol', () => {
  it('tells the infrared codes as the Hub does', () => {
    expect(irProtocol(PRONTO)).toBe('raw');
    expect(irProtocol('F9600P15ES1A0P15E')).toBe('raw');
    expect(irProtocol('G:NEC1:(1)()():3')).toBe('keycode');
  });

  it('refuses what the Hub would not send as infrared', () => {
    for (const code of [
      '0000 006D 0000',
      'FADE_UP',
      'F96P10',
      'G:MQTT:Play',
      'G:HID:x',
      'KEY_OK',
    ]) {
      expect(irProtocol(code)).toBeUndefined();
    }
  });
});

describe('commandForm', () => {
  it('opens a command with its code, protocol, repeats, port and hold behaviour', () => {
    expect(
      commandForm({
        name: 'Mute',
        keyCode: 'G:NEC1:(1)()():3',
        port: 4,
        repeats: 15,
        commandClass: 'repeatable',
      }),
    ).toEqual({
      name: 'Mute',
      protocol: 'keycode',
      code: 'G:NEC1:(1)()():3',
      repeats: 10,
      port: 4,
      commandClass: 'repeatable',
    });
  });

  it('gives a command without them the Hub’s defaults', () => {
    expect(commandForm({ name: 'Home', raw: 'HID:0C:0223', port: 9 })).toMatchObject({
      protocol: 'raw',
      repeats: 3,
      port: 0,
      commandClass: 'auto',
    });
  });
});

describe('commandProblem', () => {
  const form = commandForm({ name: 'PowerOn', raw: PRONTO });

  it('needs a name, and a code where the editor shows one', () => {
    expect(commandProblem('ir', { ...form, name: ' ' })).toBe('commands.name_required');
    expect(commandProblem('bluetooth', { ...form, code: '' })).toBe('commands.code_required');
    expect(commandProblem('network', { ...form, code: '' })).toBeNull();
  });

  it('needs an infrared code of the protocol picked', () => {
    expect(commandProblem('ir', form)).toBeNull();
    expect(commandProblem('ir', { ...form, protocol: 'keycode' })).toBe(
      'commands.code_not_keycode',
    );
    expect(commandProblem('ir', { ...form, code: 'HID:07:0028' })).toBe('commands.code_not_raw');
  });
});

describe('commandFields', () => {
  const form = commandForm({ name: ' Home ', raw: ` ${PRONTO}\n`, port: 2, repeats: 5 });

  it('sends the fields of the command’s transport only', () => {
    expect(commandFields('ir', form)).toEqual({
      name: 'Home',
      raw: PRONTO,
      repeats: 5,
      port: 2,
      commandClass: 'auto',
    });
    expect(commandFields('mqtt', form)).toEqual({ name: 'Home', commandClass: 'auto' });
    expect(commandFields('ha', form)).toEqual({ name: 'Home' });
  });
});

describe('testPress', () => {
  it('sends on the command’s port, else the device’s, else all, with the device’s repeats', () => {
    const form = commandForm({ name: 'Mute', raw: PRONTO });

    expect(testPress({ ...tv, controlPort: 1, pressMinRepeats: 0 }, { ...form, port: 4 })).toEqual({
      port: 4,
      repeats: 0,
    });
    expect(testPress({ ...tv, controlPort: 1 }, form)).toEqual({ port: 1 });
    expect(testPress(tv, form)).toEqual({ port: 7 });
  });
});
