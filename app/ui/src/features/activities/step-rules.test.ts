import { describe, expect, it } from 'vitest';
import type { ActivityStep, Device } from '../../lib/services/types';
import { withDeviceInput } from './draft';
import { commandStep, delayStep } from './sequence';
import { canWait, resend, stepRules, withoutLostWait, withRule } from './step-rules';

const player: Device = {
  id: '5',
  name: 'Player',
  type: 'BT',
  commands: [
    { name: 'Home', keyCode: 'HID:KEY_HOME' },
    { name: 'VolumeUp', keyCode: 'HID:KEY_VOLUMEUP' },
    { name: 'InputTv', keyCode: 'HID:KEY_TV' },
    { name: 'PowerToggle', keyCode: 'HID:KEY_POWER' },
  ],
};
const tv: Device = {
  id: '3',
  name: 'TV',
  type: 'Television',
  commands: ['PowerOn', 'PowerOff', 'InputHdmi1', 'Mute', 'Menu'],
};

describe('canWait', () => {
  it('needs a command of the device that something confirms', () => {
    expect(canWait(commandStep('5', 'Home'), player)).toBe(true);
    expect(canWait(commandStep('5', 'home'), player)).toBe(true);
    expect(canWait(commandStep('3', 'PowerOn'), tv)).toBe(false);
    expect(canWait(commandStep('5', 'Gone'), player)).toBe(false);
    expect(canWait(commandStep('5', 'Home'), undefined)).toBe(false);
    expect(canWait({ type: 'BTCommand', deviceId: '5', command: 'HID:KEY_HOME' }, player)).toBe(
      false,
    );
    expect(canWait(delayStep(), player)).toBe(false);
  });
});

describe('withRule', () => {
  it('stores no field for the default, and drops the condition of a verified step', () => {
    const step = commandStep('5', 'Home');
    expect(withRule(step, 'complete', 'acked')).toEqual({ ...step, complete: 'acked' });
    expect(withRule({ ...step, on_fail: 'retry' }, 'on_fail', '')).toEqual(step);

    const verified = { ...step, complete: 'verified', verify: { condition: 'on' } };
    expect(withRule(verified, 'on_fail', 'abort')).toEqual({ ...verified, on_fail: 'abort' });
    expect(withRule(verified, 'complete', '')).toEqual(step);
  });
});

describe('withoutLostWait', () => {
  it('puts a wait its command never ends back to the default, and nothing else', () => {
    const rules = { complete: 'acked', on_fail: 'abort' };
    const infrared: ActivityStep = { ...commandStep('3', 'PowerOn'), ...rules };
    expect(withoutLostWait(infrared, tv)).toEqual({
      ...commandStep('3', 'PowerOn'),
      on_fail: 'abort',
    });
    const bluetooth: ActivityStep = { ...commandStep('5', 'Home'), ...rules };
    expect(withoutLostWait(bluetooth, player)).toEqual(bluetooth);
    const verified = { ...infrared, complete: 'verified', verify: { condition: 'on' } };
    expect(withoutLostWait(verified, tv)).toEqual(verified);
  });

  it('applies to an input changed on the Inputs step', () => {
    const receiver: Device = {
      id: '8',
      name: 'Receiver',
      type: 'Combined',
      transports: ['ir', 'http'],
      commands: [
        { name: 'InputCd', transport: 'http' },
        { name: 'InputGame', transport: 'ir' },
        { name: 'InputTv', transport: 'http' },
      ],
    };
    const steps = [{ ...commandStep('8', 'InputCd'), complete: 'acked' }];
    expect(withDeviceInput(steps, receiver, 'InputTv')[0]).toHaveProperty('complete', 'acked');
    expect(withDeviceInput(steps, receiver, 'InputGame')[0]).not.toHaveProperty('complete');
  });
});

describe('resend', () => {
  const of = (device: Device, command: string) => resend(commandStep(device.id, command), device);
  /** The TV with its state read, a toggle, and a sequence of that name. */
  const macro = (name: string, ...names: string[]): Device => ({
    ...tv,
    stateSource: 'probe',
    commands: [
      'InputHdmi1',
      'Mute',
      'Menu',
      { name: 'Toggle', class: 'power_toggle' },
      {
        name,
        transport: 'macro',
        macroSteps: names.map((command) => ({ type: 'command' as const, command })),
      },
    ],
  });

  it('sends again only what does no harm, by the command’s class or name', () => {
    expect(['PowerOn', 'PowerOff', 'InputHdmi1'].map((name) => of(tv, name))).toEqual([
      'always',
      'always',
      'always',
    ]);
    expect(['Mute', 'Menu', 'Gone'].map((name) => of(tv, name))).toEqual([
      'never',
      'never',
      'never',
    ]);
    const classed = (name: string, own: string) =>
      of({ ...tv, commands: [{ name, class: own }] }, name);
    expect(classed('Netflix', 'wake')).toBe('always');
    expect(classed('PowerOn', 'action')).toBe('never');
    expect(classed('Netflix', 'unknown')).toBe('never');
    expect(classed('PowerOn', 'unknown')).toBe('always');
  });

  it('sends a power toggle again only with a device state to read', () => {
    expect(of(player, 'PowerToggle')).toBe('never');
    expect(of({ ...player, stateSource: 'assumed' }, 'PowerToggle')).toBe('never');
    expect(of({ ...player, stateSource: 'bt_link' }, 'PowerToggle')).toBe('state');
    // A command in both power sequences is the device's toggle, whatever its name.
    const both = [commandStep('0', 'Menu')];
    const toggled = { ...tv, powerOnSequence: both, powerOffSequence: both };
    expect(of(toggled, 'Menu')).toBe('never');
    expect(of({ ...toggled, stateSource: 'probe' }, 'Menu')).toBe('state');
    // Not on a Home Assistant device, where only the class says so: there it is what wakes it.
    expect(of({ ...toggled, type: 'HomeAssistant', stateSource: 'ha' }, 'Menu')).toBe('always');
  });

  it('sends a key again when it is all that wakes the device, or one of its inputs', () => {
    expect(of(player, 'Home')).toBe('never');
    const wake = [commandStep('5', 'Home')];
    expect(of({ ...player, powerOnSequence: wake }, 'Home')).toBe('always');
    const powered = [...wake, commandStep('5', 'PowerToggle')];
    expect(of({ ...player, powerOnSequence: powered }, 'Home')).toBe('never');
    const lower = [...wake, commandStep('5', 'powertoggle')];
    expect(of({ ...player, powerOnSequence: lower }, 'Home')).toBe('never');
    const inputs = [{ name: 'HDMI 1', command: 'menu' }];
    expect(of({ ...tv, inputs }, 'Menu')).toBe('always');
    // Unless its own class says what it is.
    const action = { ...tv, inputs, commands: [{ name: 'Menu', class: 'action' }] };
    expect(of(action, 'Menu')).toBe('never');
    // A volume key stays one, also as an input.
    expect(of({ ...tv, inputs: [{ name: 'x', command: 'Mute' }] }, 'Mute')).toBe('never');
  });

  it('follows the commands of a sequence', () => {
    expect(of(macro('Movie', 'Mute', 'InputHdmi1'), 'Movie')).toBe('always');
    expect(of(macro('Movie', 'Mute', 'Menu'), 'Movie')).toBe('never');
    expect(of(macro('Movie', 'Toggle', 'InputHdmi1'), 'Movie')).toBe('always');
  });

  it('sends a toggle in a sequence again only where the step is to switch the device', () => {
    const movie = macro('Movie', 'Toggle', 'Mute');
    expect(of(movie, 'Movie')).toBe('never');
    expect(resend(commandStep('3', 'Movie'), movie, true)).toBe('state');
    expect(of(macro('PowerOn', 'Toggle', 'Mute'), 'PowerOn')).toBe('state');
  });
});

describe('stepRules', () => {
  it('lists the rules that do something', () => {
    const rules = (step: ActivityStep, device: Device) => stepRules(step, device);
    const home = commandStep('5', 'Home');
    expect(rules(home, player)).toEqual([]);
    expect(rules({ ...home, complete: 'timed' }, player)).toEqual([]);
    expect(rules({ ...home, complete: 'acked', on_fail: 'abort' }, player)).toEqual([
      'acked',
      'abort',
    ]);
    // Neither does anything for this command.
    expect(rules({ ...commandStep('3', 'Mute'), complete: 'acked', on_fail: 'retry' }, tv)).toEqual(
      [],
    );
  });
});
