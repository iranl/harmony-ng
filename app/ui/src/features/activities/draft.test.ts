import { describe, expect, it } from 'vitest';
import type { Activity, ActivityStep, Device } from '../../lib/services/types';
import {
  checkDraft,
  draftChanged,
  draftFromActivity,
  duplicateDraft,
  hasNewWarning,
  inputCommands,
  inputCount,
  inputInCondition,
  isInputCommand,
  newDraft,
  nextOrder,
  powerRole,
  proposedInput,
  proposeInputs,
  replacedPower,
  saveRequest,
  withDeviceInput,
  withoutProposed,
} from './draft';
import { commandStep, delayStep, switchedStep } from './sequence';

const tv: Device = {
  id: '3',
  name: 'TV',
  type: 'Television',
  commands: ['PowerOn', 'PowerOff', 'InputHdmi1', 'InputHdmi2', 'VolumeUp'],
};
const receiver: Device = {
  id: '1',
  name: 'Receiver',
  type: 'AV Receiver',
  isPowerAlwaysOn: true,
  commands: [{ name: 'InputGame' }, { name: 'InputBluetooth' }, { name: 'InputTVAudio' }],
};
const console_: Device = {
  id: '5',
  name: 'Console',
  type: 'Game Console',
  commands: [{ name: 'PowerToggle' }],
};
const streamer: Device = { id: '2', name: 'Streamer', type: 'BT', commands: ['Home', 'Select'] };
const lamp: Device = {
  id: '6',
  name: 'Lamp',
  type: 'MQTT',
  powerOnSequence: [commandStep('6', 'On')],
  commands: [{ name: 'On' }, { name: 'Scene', class: 'input' }],
};
const devices = [tv, receiver, console_, streamer, lamp];

/** An If step with nothing wrong but its branches, which are empty. */
const condition = {
  type: 'If',
  when: { deviceId: '3', is: 'on', assumed: true },
  on_unknown: 'else',
  then: [],
  else: [],
};

const stored: Activity = {
  id: '7',
  name: 'Watch TV',
  type: 'WatchTV',
  icon: 'apple_tv.png',
  order: 3,
  isDefault: false,
  favorite: true,
  deviceIds: ['3', '1'],
  startSequence: 'IRCommand|3|InputHdmi1|300\nDelay|1500\nSwitched',
  stopSequence: [{ type: 'Command', deviceId: '3', command: 'PowerOff', commandId: 'c9', x: 1 }],
};

describe('a draft of a stored activity', () => {
  it('saves back every field it came with, the old text steps as the Hub reads them', () => {
    expect(saveRequest(draftFromActivity(stored))).toEqual({
      id: '7',
      name: 'Watch TV',
      type: 'WatchTV',
      icon: 'apple_tv.png',
      order: 3,
      isDefault: false,
      favorite: true,
      deviceIds: ['3', '1'],
      startSequence: [
        { type: 'Command', deviceId: '3', command: 'InputHdmi1', delay: 300 },
        { type: 'Delay', deviceId: '0', command: '', delay: 1500 },
        { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 },
      ],
      stopSequence: [
        { type: 'Command', deviceId: '3', command: 'PowerOff', commandId: 'c9', x: 1 },
      ],
    });
  });

  it('is unchanged until something is edited; the name is saved trimmed', () => {
    const saved = draftFromActivity(stored);
    const draft = draftFromActivity(stored);

    expect(draftChanged(draft, saved)).toBe(false);
    draft.name = ' Watch TV ';
    expect(draftChanged(draft, saved)).toBe(false);
    draft.deviceIds = ['1', '3'];
    expect(draftChanged(draft, saved)).toBe(true);
  });

  it('keeps a device listed twice once, at its first place', () => {
    expect(draftFromActivity({ ...stored, deviceIds: ['3', '1', '3'] }).deviceIds).toEqual([
      '3',
      '1',
    ]);
  });
});

describe('new activities', () => {
  it('go after the highest order, 99 at most', () => {
    expect(nextOrder([])).toBe(0);
    expect(nextOrder([stored, { ...stored, order: 10 }])).toBe(11);
    expect(nextOrder([{ ...stored, order: 99 }])).toBe(99);
  });

  it('start empty, as Custom activities with no id', () => {
    const draft = newDraft([stored]);

    expect(saveRequest(draft)).toEqual({
      type: 'Custom',
      name: '',
      icon: 'watchtv.png',
      order: 4,
      deviceIds: [],
      startSequence: [],
      stopSequence: [],
    });
  });

  it('copy the devices and steps of another, under a new name, with no id', () => {
    const request = saveRequest(duplicateDraft(stored, [stored], 'Watch TV (copy)'));

    expect(request.id).toBeUndefined();
    expect(request).toMatchObject({ name: 'Watch TV (copy)', order: 4, deviceIds: ['3', '1'] });
    expect(request.startSequence).toHaveLength(3);
  });
});

describe('inputs', () => {
  it('are the commands named Input<Name>, or classed as input', () => {
    expect(inputCommands(tv)).toEqual(['InputHdmi1', 'InputHdmi2']);
    expect(inputCommands(lamp)).toEqual(['Scene']);
    expect(isInputCommand({ name: 'InputHdmi1', class: 'action' })).toBe(false);
    expect(isInputCommand('Input')).toBe(false);
  });

  it('change in place, keeping the delay and hold of the step', () => {
    const steps = [commandStep('2', 'Home'), { ...commandStep('3', 'InputHdmi1'), delay: 400 }];

    expect(withDeviceInput(steps, tv, 'InputHdmi2')).toEqual([
      commandStep('2', 'Home'),
      { ...commandStep('3', 'InputHdmi2'), delay: 400 },
    ]);
    expect(withDeviceInput(steps, tv, null)).toEqual([commandStep('2', 'Home')]);
  });

  it('go before the Switched point when added', () => {
    const steps = [commandStep('2', 'Home'), switchedStep(), delayStep()];

    expect(withDeviceInput(steps, tv, 'InputHdmi1')).toEqual([
      commandStep('2', 'Home'),
      commandStep('3', 'InputHdmi1'),
      switchedStep(),
      delayStep(),
    ]);
    expect(withDeviceInput([], tv, 'InputHdmi1')).toEqual([commandStep('3', 'InputHdmi1')]);
  });

  it('are proposed when a device has one, or one named after another device', () => {
    expect(proposedInput(lamp, [])).toBe('Scene');
    expect(proposedInput(receiver, [console_])).toBe('InputGame');
    expect(proposedInput(receiver, [streamer])).toBe('InputBluetooth');
    expect(proposedInput(receiver, [tv])).toBe('InputTVAudio');
    expect(proposedInput(tv, [receiver, console_])).toBeNull();
  });

  it('are proposed only for the devices that have none yet', () => {
    const draft = { ...newDraft([]), deviceIds: ['3', '1', '5', '6'] };
    draft.startSequence = [commandStep('6', 'Scene')];

    const { startSequence, proposed } = proposeInputs(draft, devices);

    expect([...proposed]).toEqual([['1', 'InputGame']]);
    expect(startSequence).toEqual([commandStep('6', 'Scene'), commandStep('1', 'InputGame')]);
  });

  it('are not proposed beside one under a condition, which that would defeat', () => {
    const condition: ActivityStep = {
      type: 'If',
      when: { deviceId: '1', is: 'on', at: 'start' },
      on_unknown: 'else',
      then: [],
      else: [commandStep('1', 'InputGame')],
    };
    const draft = { ...newDraft([]), deviceIds: ['1', '5', '6'], startSequence: [condition] };
    expect(inputInCondition(draft, receiver)).toBe(true);
    expect(inputInCondition(draft, lamp)).toBe(false);
    expect(inputCount(draft, devices)).toEqual({ set: 1, total: 2 });

    const { startSequence, proposed } = proposeInputs(draft, devices);
    expect([...proposed]).toEqual([['6', 'Scene']]);
    expect(startSequence).toEqual([condition, commandStep('6', 'Scene')]);
    // One that is sent whatever the condition says is the activity's input.
    const both = { ...draft, startSequence: [condition, commandStep('1', 'InputBluetooth')] };
    expect(inputInCondition(both, receiver)).toBe(false);
  });

  it('are taken back without the steps added since, nor an input changed since', () => {
    const added = [commandStep('5', 'PowerToggle'), delayStep()];
    const draft = { ...newDraft([]), deviceIds: ['3', '1', '5'] };
    draft.startSequence = [commandStep('1', 'InputGame'), ...added, commandStep('3', 'InputHdmi2')];
    const proposed = new Map([
      ['1', 'InputGame'],
      ['3', 'InputHdmi1'],
    ]);

    expect(withoutProposed(draft, proposed, devices)).toEqual([
      ...added,
      commandStep('3', 'InputHdmi2'),
    ]);
  });
});

describe('a device the Hub lists without a type', () => {
  it('still names the input it is plugged into', () => {
    const box = { id: '9', name: 'Game box', commands: ['Home'] } as unknown as Device;

    expect(proposedInput(receiver, [box])).toBe('InputGame');
  });
});

describe('powerRole', () => {
  it('says how the Hub powers the device', () => {
    expect(powerRole(receiver)).toBe('always_on');
    expect(powerRole(lamp)).toBe('sequence');
    expect(powerRole(tv)).toBe('discrete');
    expect(powerRole(console_)).toBe('toggle');
    expect(powerRole(streamer)).toBe('none');
  });
});

describe('replacedPower', () => {
  const ha: Device = {
    id: '8',
    name: 'Fan',
    type: 'HomeAssistant',
    commands: [
      { name: 'Start', class: 'power_on' },
      { name: 'Switch', class: 'power_toggle' },
      { name: 'Power', class: 'action' },
      { name: 'PowerOff' },
    ],
  };
  const replaced = (
    sequence: 'start' | 'stop',
    steps: ActivityStep[],
    { deviceIds = ['3', '1', '5', '8'], id = '7' } = {},
  ) => {
    const draft = draftFromActivity({
      ...stored,
      id,
      deviceIds,
      startSequence: [],
      stopSequence: [],
      [`${sequence}Sequence`]: steps,
    });
    return replacedPower(draft, sequence, [...devices, ha]).map(({ name }) => name);
  };

  it('counts the command of that sequence, letter case aside', () => {
    expect(replaced('start', [commandStep('3', 'poweron')])).toEqual(['TV']);
    expect(replaced('stop', [commandStep('3', 'PowerOff')])).toEqual(['TV']);
    expect(replaced('start', [commandStep('3', 'PowerOff')])).toEqual([]);
    expect(replaced('stop', [commandStep('3', 'PowerOn')])).toEqual([]);
    expect(replaced('start', [commandStep('3', 'InputHdmi1'), delayStep()])).toEqual([]);
  });

  it.each(['PowerToggle', 'Power'])('counts %s both ways', (command) => {
    expect(replaced('start', [commandStep('5', command)])).toEqual(['Console']);
    expect(replaced('stop', [commandStep('5', command)])).toEqual(['Console']);
  });

  it('leaves out a device that is always on, which the Hub never switches', () => {
    expect(replaced('start', [commandStep('1', 'PowerOn')])).toEqual([]);
    expect(replaced('stop', [commandStep('1', 'PowerOff')])).toEqual([]);
  });

  it('leaves out a device outside the activity, unless the turn-on steps name it', () => {
    // The Hub adds the devices of the turn-on steps to the activity's own (config_store.c).
    expect(replaced('stop', [commandStep('3', 'PowerOff')], { deviceIds: ['5'] })).toEqual([]);
    expect(replaced('start', [commandStep('3', 'PowerOn')], { deviceIds: ['5'] })).toEqual(['TV']);
  });

  it('goes by the class of a Home Assistant command, its name only without one', () => {
    expect(replaced('start', [commandStep('8', 'Start')])).toEqual(['Fan']);
    expect(replaced('stop', [commandStep('8', 'Start')])).toEqual([]);
    expect(replaced('stop', [commandStep('8', 'Switch')])).toEqual(['Fan']);
    expect(replaced('start', [commandStep('8', 'Power')])).toEqual([]);
    expect(replaced('stop', [commandStep('8', 'PowerOff')])).toEqual(['Fan']);
    expect(replaced('start', [commandStep('8', 'PowerOn')])).toEqual([]);
  });

  it('finds none for Power Off, which has no devices of its own', () => {
    expect(replaced('start', [commandStep('3', 'PowerOff')], { id: '-1' })).toEqual([]);
    expect(replaced('stop', [commandStep('3', 'PowerOn')], { id: '-1' })).toEqual([]);
  });
});

describe('checkDraft', () => {
  it('finds nothing in a consistent activity', () => {
    const draft = { ...newDraft([]), name: 'TV', deviceIds: ['3'] };
    draft.startSequence = [commandStep('3', 'inputhdmi1'), delayStep(), switchedStep()];
    draft.stopSequence = [commandStep('2', 'HID:KEY_HOME')];

    expect(checkDraft(draft, devices)).toEqual([]);
  });

  it('lists errors first, then warnings, with where they are', () => {
    const draft = { ...newDraft([]), name: ' ', deviceIds: ['3', '42'] };
    draft.startSequence = [
      commandStep('3', 'InputHdmi1'),
      commandStep('3', 'Mute'),
      commandStep('9', 'PowerOn'),
      commandStep('3', ''),
      commandStep('3', 'InputHdmi2'),
      commandStep('5', 'PowerToggle'),
      switchedStep(),
      switchedStep(),
    ];

    expect(checkDraft(draft, devices)).toEqual([
      { level: 'error', code: 'name_missing' },
      {
        level: 'error',
        code: 'step_device_missing',
        sequence: 'start',
        step: 3,
        command: 'PowerOn',
      },
      { level: 'error', code: 'step_command_missing', sequence: 'start', step: 4 },
      { level: 'warning', code: 'device_missing', device: '42' },
      {
        level: 'warning',
        code: 'step_command_unknown',
        sequence: 'start',
        step: 2,
        device: 'TV',
        command: 'Mute',
      },
      {
        level: 'warning',
        code: 'input_twice',
        sequence: 'start',
        step: 5,
        device: 'TV',
        command: 'InputHdmi2',
      },
      {
        level: 'warning',
        code: 'step_device_outside',
        sequence: 'start',
        step: 6,
        device: 'Console',
      },
      { level: 'warning', code: 'switched_twice', sequence: 'start', step: 8 },
    ]);
  });

  it('checks the steps in the branches of an If step, at the step', () => {
    const draft = { ...newDraft([]), name: 'TV', deviceIds: ['3'] };
    const nested = { ...condition, then: [commandStep('9', 'Play')] };
    draft.startSequence = [
      delayStep(),
      { ...condition, then: [commandStep('3', 'InputHdmi1')], else: [nested, delayStep()] },
      { ...condition, then: [commandStep('6', 'Scene')] },
    ];

    expect(checkDraft(draft, devices)).toEqual([
      {
        level: 'error',
        code: 'step_device_missing',
        sequence: 'start',
        step: 2,
        command: 'Play',
      },
      {
        level: 'warning',
        code: 'step_device_outside',
        sequence: 'start',
        step: 3,
        device: 'Lamp',
      },
    ]);
  });

  it('finds a wait that nothing ends, on a Hub that runs the rules', () => {
    const draft = { ...newDraft([]), name: 'TV', deviceIds: ['3'] };
    draft.stopSequence = [delayStep(), { ...commandStep('3', 'InputHdmi1'), complete: 'acked' }];

    expect(checkDraft(draft, devices)).toEqual([]);
    expect(checkDraft(draft, devices, true)).toEqual([
      {
        level: 'warning',
        code: 'step_unconfirmed',
        sequence: 'stop',
        step: 2,
        command: 'InputHdmi1',
      },
    ]);
  });

  it('finds such a wait in a branch of an If step, at the step', () => {
    const draft = { ...newDraft([]), name: 'TV', deviceIds: ['3'] };
    const wait = { ...commandStep('3', 'InputHdmi1'), complete: 'acked' };
    draft.startSequence = [{ ...condition, else: [wait] }];

    expect(checkDraft(draft, devices)).toEqual([]);
    expect(checkDraft(draft, devices, true)).toEqual([
      {
        level: 'warning',
        code: 'step_unconfirmed',
        sequence: 'start',
        step: 1,
        command: 'InputHdmi1',
      },
    ]);
  });

  it('finds what the Hub refuses in a condition, each problem once', () => {
    const draft = { ...newDraft([]), name: 'TV', deviceIds: ['3', '5'] };
    const gone = { deviceId: '99', is: 'on' };
    const noInput = { deviceId: '3', is: 'input', value: 'HDMI 9' };
    draft.startSequence = [
      delayStep(),
      { type: 'If', when: { all: [gone, { not: gone }, noInput] }, then: [], else: [] },
      {
        ...condition,
        then: [commandStep('3', ''), commandStep('5', 'PowerToggle')],
        else: [{ ...condition, else: [commandStep('5', '')] }],
      },
    ];

    const at = { level: 'error', sequence: 'start' };
    expect(checkDraft(draft, devices)).toEqual([
      { ...at, code: 'condition_device_missing', step: 2 },
      { ...at, code: 'condition_state_missing', step: 2, device: 'TV' },
      { ...at, code: 'condition_unknown_missing', step: 2 },
      { ...at, code: 'condition_empty', step: 2 },
      { ...at, code: 'step_command_missing', step: 3 },
      { ...at, code: 'condition_power', step: 3, device: 'Console', command: 'PowerToggle' },
    ]);
    // Without the devices, only what the step itself says.
    expect(checkDraft(draft, null).map(({ code }) => code)).toEqual([
      'condition_unknown_missing',
      'condition_empty',
      'step_command_missing',
    ]);
  });

  it('warns of a condition on a state that the Hub never knows', () => {
    const draft = { ...newDraft([]), name: 'TV', deviceIds: ['3'] };
    const when = { deviceId: '3', is: 'on' };
    const step = { ...condition, when, then: [delayStep()] };
    draft.stopSequence = [step];
    const seen = devices.map((device) => ({ ...device, stateSource: 'probe' as const }));

    expect(checkDraft(draft, seen)).toEqual([]);
    expect(checkDraft(draft, devices)).toEqual([
      { level: 'warning', code: 'condition_never_known', sequence: 'stop', step: 1, device: 'TV' },
    ]);
    draft.stopSequence = [{ ...step, when: { ...when, assumed: true } }];
    expect(checkDraft(draft, devices)).toEqual([]);
  });

  it('finds a wait for a state that its device cannot show', () => {
    const draft = { ...newDraft([]), name: 'TV', deviceIds: ['3'] };
    draft.startSequence = [
      { ...commandStep('3', 'InputHdmi1'), complete: 'verified', verify: { condition: 'on' } },
    ];
    const seen = devices.map((device) => ({ ...device, stateSource: 'probe' as const }));

    expect(checkDraft(draft, devices)).toEqual([]);
    expect(checkDraft(draft, seen, true)).toEqual([]);
    expect(checkDraft(draft, devices, true)).toEqual([
      { level: 'warning', code: 'step_unverified', sequence: 'start', step: 1, device: 'TV' },
    ]);
  });

  it('finds such a state in a branch of an If step, at the step', () => {
    const draft = { ...newDraft([]), name: 'TV', deviceIds: ['3'] };
    const verified = {
      ...commandStep('3', 'InputHdmi1'),
      complete: 'verified',
      verify: { condition: 'on' },
    };
    draft.startSequence = [{ ...condition, then: [verified] }];
    const seen = devices.map((device) => ({ ...device, stateSource: 'probe' as const }));

    expect(checkDraft(draft, seen, true)).toEqual([]);
    expect(checkDraft(draft, devices, true)).toEqual([
      { level: 'warning', code: 'step_unverified', sequence: 'start', step: 1, device: 'TV' },
    ]);
  });

  it('lets the Power Off steps name any device', () => {
    const powerOff = { ...newDraft([]), id: '-1', name: 'PowerOff' };
    powerOff.startSequence = [commandStep('3', 'PowerOff')];

    expect(checkDraft(powerOff, devices)).toEqual([]);
  });
});

describe('hasNewWarning', () => {
  const saved = { ...newDraft([]), id: '2', name: 'TV', deviceIds: ['3'] };
  saved.startSequence = [delayStep(), commandStep('3', 'Mute')];

  it('leaves out the warnings the activity was stored with, moved steps included', () => {
    expect(hasNewWarning(saved, saved, devices)).toBe(false);
    const moved = { ...saved, startSequence: [...saved.startSequence].reverse() };
    expect(hasNewWarning(moved, saved, devices)).toBe(false);
  });

  it('finds the one a change brought, and leaves errors to checkDraft', () => {
    expect(hasNewWarning({ ...saved, deviceIds: [] }, saved, devices)).toBe(true);
    expect(hasNewWarning({ ...saved, name: '' }, saved, devices)).toBe(false);
  });
});
