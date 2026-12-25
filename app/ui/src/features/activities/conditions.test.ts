import { describe, expect, it } from 'vitest';
import { snapshotWith } from '../../test/fixtures/snapshot';
import type { Device, StepCondition } from '../../lib/services/types';
import {
  conditionLeaves,
  conditionStep,
  conditionText,
  deviceStates,
  hasStepConditions,
  neverKnown,
  newLeaf,
  readCondition,
  stateRefused,
  withDevice,
  withMoment,
  withState,
  withWait,
  writeCondition,
} from './conditions';

const inputs = [
  { name: 'HDMI 1', command: 'InputHdmi1' },
  { name: '', command: '' },
];
const lamp: Device = { id: '9', name: 'Lamp', type: 'Light', commands: ['On'] };
const tv: Device = {
  id: '3',
  name: 'TV',
  type: 'Television',
  commands: ['InputHdmi1'],
  inputs,
  stateSource: 'plugin',
  plugin: 'tv',
};
const box: Device = {
  id: '5',
  name: 'Box',
  type: 'BT',
  commands: ['Home'],
  inputs,
  stateSource: 'bt_link',
  bdaddr: 'AA:BB:CC:DD:EE:FF',
};
const devices = [lamp, tv, box];
const on: StepCondition = { deviceId: '3', is: 'on' };
const off: StepCondition = { deviceId: '5', is: 'off', at: 'start' };

describe('hasStepConditions', () => {
  it('follows the capability of the Hub', () => {
    expect(hasStepConditions({})).toBe(false);
    expect(hasStepConditions({ snapshot: snapshotWith('fsm') })).toBe(false);
    expect(hasStepConditions({ snapshot: snapshotWith('step_conditions') })).toBe(true);
  });
});

describe('a condition as rows', () => {
  it.each<[string, StepCondition]>([
    ['one state', on],
    ['a negated state', { not: on }],
    ['all of several', { all: [on, { not: off }] }],
    ['any of several', { any: [on, off] }],
  ])('reads and writes %s', (_, when) => {
    const form = readCondition(when);
    expect(form).not.toBeNull();
    expect(writeCondition(form!)).toEqual(when);
  });

  it('drops the group around the last state', () => {
    const form = readCondition({ any: [on, off] })!;
    expect(form.mode).toBe('any');
    expect(writeCondition({ ...form, rows: form.rows.slice(0, 1) })).toEqual(on);
  });

  it.each<[string, unknown]>([
    ['a negated group', { not: { all: [on, off] } }],
    ['a group in a group', { all: [on, { any: [on, off] }] }],
    ['a double negation', { not: { not: on } }],
    ['an empty group', { all: [] }],
    ['nothing', undefined],
  ])('has no rows for %s', (_, when) => {
    expect(readCondition(when)).toBeNull();
  });

  it('finds every state in the groups', () => {
    expect(conditionLeaves({ all: [on, { not: { any: [off, on] } }] })).toEqual([on, off, on]);
    expect(conditionLeaves(undefined)).toEqual([]);
  });
});

describe('changing a state', () => {
  it('keeps what fits and drops what the Hub refuses with the new state', () => {
    const leaf = { ...on, wait_ms: 500, assumed: true, later: 1 } as StepCondition;
    expect(withState(leaf, 'input=HDMI 1')).toEqual({ ...leaf, is: 'input', value: 'HDMI 1' });
    expect(withState({ ...leaf, is: 'input', value: 'HDMI 1' }, 'off')).toEqual({
      ...leaf,
      is: 'off',
    });
    expect(withState(leaf, 'link_up')).toEqual({
      deviceId: '3',
      is: 'link_up',
      wait_ms: 500,
      later: 1,
    });
    expect(withState(leaf, 'available')).toEqual({ deviceId: '3', is: 'available', later: 1 });
  });

  it('starts anew on another device, at the same moment', () => {
    const leaf = { deviceId: '3', is: 'input', value: 'HDMI 1', at: 'start', assumed: true };
    expect(withDevice(leaf, '5')).toEqual({ deviceId: '5', is: 'on', at: 'start' });
  });

  it('has a wait only for the state now', () => {
    expect(withWait(on, 3000)).toEqual({ ...on, wait_ms: 3000 });
    expect(withWait({ ...on, wait_ms: 3000 }, 0)).toEqual(on);
    expect(withMoment({ ...on, wait_ms: 3000 }, true)).toEqual({ ...on, at: 'start' });
    expect(withMoment({ ...on, at: 'start' }, false)).toEqual(on);
  });
});

describe('the states of a device', () => {
  it('offers what its source can show', () => {
    expect(deviceStates(lamp)).toEqual(['on', 'off']);
    expect(deviceStates(tv)).toEqual(['on', 'off', 'input=HDMI 1', 'available']);
    expect(deviceStates(box)).toEqual(['on', 'off', 'available', 'link_up']);
  });

  it('knows what the Hub refuses', () => {
    expect(stateRefused({ is: 'input', value: 'HDMI 1' }, tv)).toBe(false);
    expect(stateRefused({ is: 'input', value: 'hdmi 1' }, tv)).toBe(true);
    expect(stateRefused({ is: 'link_up' }, box)).toBe(false);
    expect(stateRefused({ is: 'link_up' }, tv)).toBe(true);
    expect(stateRefused({ is: 'on' }, lamp)).toBe(false);
    // Without an address of its own the Hub takes its default host.
    expect(stateRefused({ is: 'link_up' }, { ...box, bdaddr: undefined })).toBe(false);
    const combined = { ...tv, type: 'Combined', transports: ['ir', 'bt'] };
    expect(stateRefused({ is: 'link_up' }, combined)).toBe(false);
    expect(stateRefused({ is: 'link_up' }, { ...combined, transports: ['ir'] })).toBe(true);
  });

  it('knows what the Hub never knows, unless it may take what it believes', () => {
    expect(neverKnown({ is: 'on' }, lamp)).toBe(true);
    expect(neverKnown({ is: 'on', assumed: true }, lamp)).toBe(false);
    expect(neverKnown({ is: 'on' }, tv)).toBe(false);
    expect(neverKnown({ is: 'input', value: 'HDMI 1' }, tv)).toBe(false);
    // A Bluetooth link shows no input.
    expect(neverKnown({ is: 'input', value: 'HDMI 1' }, box)).toBe(true);
    // The Hub knows its own link, whatever the state comes from.
    expect(neverKnown({ is: 'link_up' }, { ...box, stateSource: 'probe' })).toBe(false);
  });
});

describe('a new If step', () => {
  it('asks about the first device whose state the Hub knows, and leaves the unknown open', () => {
    expect(conditionStep(devices)).toEqual({
      type: 'If',
      when: { deviceId: '3', is: 'on', at: 'start' },
      then: [],
      else: [],
    });
    expect(newLeaf([lamp]).deviceId).toBe('9');
    expect(newLeaf([]).deviceId).toBe('');
  });
});

describe('conditionText', () => {
  it('writes groups in groups', () => {
    const when = { all: [on, { not: { any: [off, { deviceId: '3', is: 'available' }] } }] };
    expect(conditionText(when, devices)).toBe(
      'all of (TV: On, not (one of (Box: Off, TV: Reachable)))',
    );
    expect(conditionText({ deviceId: 7, is: 'on' }, devices)).toBe('Deleted device: On');
  });
});
