import { describe, expect, it } from 'vitest';
import { commandOf } from '../../lib/services/devices';
import type { ActivityStep, Device } from '../../lib/services/types';
import { withDeviceInput } from './draft';
import { commandStep, delayStep } from './sequence';
import {
  canWait,
  endsBeforeResend,
  hasLostState,
  resend,
  rulesText,
  stateConditions,
  stepPowers,
  stepRules,
  withCondition,
  withoutLostWait,
  withRule,
} from './step-rules';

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

describe('stateConditions', () => {
  const inputs = [
    { name: 'HDMI 1', command: 'InputHdmi1' },
    { name: 'Game', command: 'InputGame' },
  ];
  const seen: Device = { ...tv, stateSource: 'ha', inputs };
  const of = (command: string, device: Device, turnsOff = false) =>
    stateConditions(commandStep(device.id, command), device, turnsOff);

  it('is empty without a state source, or once the device lost what its source needs', () => {
    expect(of('PowerOn', tv)).toEqual([]);
    expect(of('PowerOn', { ...tv, stateSource: 'assumed' })).toEqual([]);
    expect(of('PowerOn', { ...tv, stateSource: 'bt_link' })).toEqual([]);
    expect(of('PowerOn', { ...tv, stateSource: 'plugin' })).toEqual([]);
    expect(stateConditions(commandStep('3', 'PowerOn'), undefined)).toEqual([]);
    const raw = { type: 'BTCommand', deviceId: '3', command: 'HID:KEY_HOME' };
    expect(stateConditions(raw, seen)).toEqual([]);
  });

  it('gives what each source can report', () => {
    expect(of('PowerOn', { ...seen, stateSource: 'probe' })).toEqual(['on', 'off']);
    const linked: Device = { ...seen, stateSource: 'bt_link', bdaddr: '00:11:22:33:44:55' };
    expect(of('PowerOn', linked)).toEqual(['on', 'off', 'link_up']);
    // An older file names the host in `btHost`.
    const older: Device = { ...linked, bdaddr: undefined, btHost: linked.bdaddr };
    expect(of('PowerOn', older)).toEqual(['on', 'off', 'link_up']);
    const all = ['on', 'off', 'input=HDMI 1', 'input=Game'];
    expect(of('PowerOn', seen)).toEqual(all);
    expect(of('PowerOn', { ...seen, stateSource: 'plugin', plugin: 'tv' })).toEqual(all);
  });

  it('starts with what the command leads to', () => {
    expect(of('PowerOff', seen)[0]).toBe('off');
    expect(of('PowerOn', seen, true)[0]).toBe('on');
    expect(of('Menu', seen)[0]).toBe('on');
    expect(of('Menu', seen, true)[0]).toBe('off');
    // The Hub refuses an input that another command selects.
    expect(of('inputhdmi1', seen)).toEqual(['input=HDMI 1', 'on', 'off']);
  });

  it('takes the input of a Home Assistant select from the step’s value', () => {
    const select: Device = {
      ...seen,
      type: 'HomeAssistant',
      commands: ['Source'],
      inputs: inputs.map(({ name }) => ({ name, command: 'Source' })),
    };
    expect(of('Source', select)).toEqual(['input=HDMI 1', 'input=Game', 'on', 'off']);
    const game = { ...commandStep('3', 'Source'), value: 'Game' };
    expect(stateConditions(game, select)).toEqual(['input=Game', 'on', 'off']);
  });
});

describe('a verified step', () => {
  const probed: Device = { ...tv, stateSource: 'probe' };
  const on = withCondition(commandStep('3', 'PowerOn'), probed, 'on');

  it('keeps its time, and waits longer for a Bluetooth link to close', () => {
    expect(on).toEqual({
      ...commandStep('3', 'PowerOn'),
      complete: 'verified',
      verify: { condition: 'on' },
    });
    const linked: Device = { ...tv, stateSource: 'bt_link', bdaddr: '00:11:22:33:44:55' };
    expect(withCondition(on, linked, 'off').verify).toEqual({
      condition: 'off',
      timeout_ms: 30000,
    });
    const timed = { ...on, verify: { condition: 'on', timeout_ms: 5000 } };
    expect(withCondition(timed, linked, 'off').verify).toEqual({
      condition: 'off',
      timeout_ms: 5000,
    });
  });

  it('is lost when the state can no longer show its condition', () => {
    expect(hasLostState(on, probed)).toBe(false);
    expect(hasLostState(on, tv)).toBe(true);
    expect(hasLostState(on, undefined)).toBe(false);
    expect(hasLostState(commandStep('3', 'PowerOn'), tv)).toBe(false);
    expect(hasLostState(withCondition(on, probed, 'link_up'), probed)).toBe(true);
    expect(hasLostState({ ...on, verify: undefined }, probed)).toBe(true);
  });

  it('is in the rules by what it waits for, while the device has a state', () => {
    expect(stepRules(on, probed)).toEqual(['verified']);
    expect(stepRules(on, tv)).toEqual([]);
    expect(rulesText(['verified', 'abort'], 'on')).toBe(
      'Waits for the state “On” · Stops if it fails',
    );
    expect(rulesText(['verified'], 'input=HDMI 1')).toBe('Waits for the state “Input HDMI 1”');
    expect(rulesText(['verified'], 'link_up')).toBe('Waits for the state “Bluetooth link open”');
    expect(rulesText(['verified'])).toBe('Waits for the device’s state');
  });

  it('ends before a toggle can be sent again unless it waits for more than 45 s', () => {
    const waiting = (timeout_ms: number) => ({ ...on, verify: { condition: 'on', timeout_ms } });
    expect(endsBeforeResend(on)).toBe(true);
    expect(endsBeforeResend(waiting(45000))).toBe(true);
    expect(endsBeforeResend(waiting(46000))).toBe(false);
    expect(endsBeforeResend(commandStep('3', 'PowerToggle'))).toBe(false);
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
    const linked: Device = { ...player, stateSource: 'bt_link' };
    expect(of(linked, 'PowerToggle')).toBe('never');
    expect(of({ ...linked, bdaddr: '00:11:22:33:44:55' }, 'PowerToggle')).toBe('state');
    // A command in both power sequences is the device's toggle, whatever its name.
    const both = [commandStep('0', 'Menu')];
    const toggled = { ...tv, powerOnSequence: both, powerOffSequence: both };
    expect(of(toggled, 'Menu')).toBe('never');
    expect(of({ ...toggled, stateSource: 'probe' }, 'Menu')).toBe('state');
    // Not beside its own PowerOn and PowerOff; another device's do not count.
    const beside: Device = {
      ...tv,
      stateSource: 'probe',
      powerOnSequence: [...both, commandStep('0', 'PowerOn')],
      powerOffSequence: [...both, commandStep('0', 'PowerOff')],
    };
    expect(of(beside, 'Menu')).toBe('never');
    expect(of({ ...beside, commands: ['Menu'] }, 'Menu')).toBe('state');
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
    // An input picked in the device's menu has no command (docs/API.md 4.6a).
    const menu = [{ name: 'TV' }] as Device['inputs'];
    expect(of({ ...tv, inputs: menu }, 'Menu')).toBe('never');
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

  it('sends a verified sequence again as a whole, by its own class', () => {
    const verified = (device: Device, command: string) =>
      resend({ ...commandStep('3', command), complete: 'verified' }, device);
    expect(verified(macro('Movie', 'InputHdmi1'), 'Movie')).toBe('never');
    expect(verified(macro('PowerOn', 'Mute'), 'PowerOn')).toBe('always');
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

describe('stepPowers', () => {
  const macro = (name: string, ...sent: string[]) => ({
    name,
    transport: 'macro',
    macroSteps: sent.map((command) => ({ type: 'command' as const, command })),
  });
  const device: Device = {
    id: '8',
    name: 'Box',
    type: 'IR',
    commands: [
      'PowerToggle',
      { name: 'Start', class: 'power_on' },
      { name: 'Nudge', class: 'wake' },
      { name: 'PowerOff', class: 'action' },
      'Home',
      'Menu',
      macro('Night', 'Menu', 'powertoggle'),
      macro('Guide', 'Home', 'Menu'),
    ],
  };
  const powers = (command: string, of = device) => stepPowers(commandStep('8', command), of);

  it('tells by the class, else by the name, also inside a sequence', () => {
    const all = device.commands.map((command) => commandOf(command).name);
    expect(all.filter((name) => powers(name))).toEqual(['PowerToggle', 'Start', 'Nudge', 'Night']);
    // One the device no longer has: by its name alone.
    expect(powers('PowerOn')).toBe(true);
    expect(powers('Gone')).toBe(false);
    expect(powers('PowerOn', { ...device, type: 'HomeAssistant' })).toBe(false);
    expect(powers('')).toBe(false);
    expect(stepPowers({ type: 'BTCommand', deviceId: '8', command: 'HID:KEY_POWER' }, device)).toBe(
      false,
    );
  });

  it('counts the key that wakes the device, unless its turn-on steps have a power command', () => {
    const wakes = { ...device, powerOnSequence: [commandStep('8', 'Home')] };
    expect(powers('Home', wakes)).toBe(true);
    expect(powers('Guide', wakes)).toBe(true);
    expect(powers('Menu', wakes)).toBe(false);
    const both = [commandStep('8', 'PowerToggle'), commandStep('8', 'Home')];
    expect(powers('Home', { ...device, powerOnSequence: both })).toBe(false);
    // One the device no longer has counts by its name, as on the Hub.
    const gone = [commandStep('8', 'PowerOn'), commandStep('8', 'Home')];
    expect(powers('Home', { ...device, powerOnSequence: gone })).toBe(false);
    expect(powers('Home', { ...device, type: 'HomeAssistant', powerOnSequence: gone })).toBe(true);
  });
});
