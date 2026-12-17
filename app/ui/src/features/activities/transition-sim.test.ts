import { describe, expect, it } from 'vitest';
import type { Activity, Device } from '../../lib/services/types';
import { inventoryFixture } from '../../test/fixtures/inventory';
import {
  empty,
  movie,
  powerOffEntry,
  transitionActivities as activities,
  transitionDevices as devices,
} from '../../test/fixtures/transition';
import { simulateTransition, type TransitionPlan } from './transition-sim';

/** The main queue as `[kind, deviceId, command, delay, start]`, markers as `[kind, start]`. */
function rows(plan: TransitionPlan | null): unknown[] {
  return (plan?.timeline ?? []).map((entry) =>
    entry.kind === 'handover' || entry.kind === 'switched'
      ? [entry.kind, entry.start]
      : [entry.kind, entry.deviceId, entry.command, entry.delay, entry.start],
  );
}

const deferred = (plan: TransitionPlan | null): unknown[] =>
  (plan?.deferred ?? []).map(({ source, deviceId, command, delay, at }) => [
    source,
    deviceId,
    command,
    delay,
    at,
  ]);

const totals = (plan: TransitionPlan | null): unknown[] => [
  plan?.stepCount,
  plan?.switchedAt,
  plan?.endAt,
];

const activity = (fields: Partial<Activity>): Activity => ({ ...empty, id: '1100', ...fields });

describe('simulateTransition', () => {
  it('has nothing to do when from and to are the same activity', () => {
    expect(simulateTransition('1001', '1001', activities, devices)).toBeNull();
    expect(simulateTransition('-1', '-1', activities, devices)).toBeNull();
  });

  // The plans below are what the legacy `simulateActivityTransition` returns for the same
  // activities and devices: they were taken by running it on these fixtures, and the new module
  // was compared with it on every pair of them, with and without the Power off entry.
  describe('gives the legacy plans', () => {
    it('Watch TV to Listen to Music: handover, the TV off, shared devices left on', () => {
      const plan = simulateTransition('1001', '1002', activities, devices);
      expect(rows(plan)).toEqual([
        ['command', '2002', 'KEY_ENTER', 300, 0],
        ['handover', 300],
        ['command', '2001', 'PowerOff', 500, 300],
        ['command', '2002', 'PowerToggle', 250, 800],
        ['delay', '0', '', 700, 1050],
        ['command', '2004', 'Play', 400, 1750],
        ['switched', 2150],
      ]);
      expect(deferred(plan)).toEqual([['stop', '2001', 'PowerOff', 250, 300]]);
      expect(totals(plan)).toEqual([6, 2150, 2150]);
    });

    it('Listen to Music to Watch TV: no handover, the start tail deferred after the switch', () => {
      const plan = simulateTransition('1002', '1001', activities, devices);
      expect(rows(plan)).toEqual([
        ['command', '2004', 'Play', 250, 0],
        ['command', '2001', 'PowerOn', 250, 250],
        ['delay', '0', '', 1500, 500],
        ['command', '2001', 'Input HDMI 1', 250, 2000],
        ['switched', 2250],
      ]);
      expect(deferred(plan)).toEqual([
        ['start', '2004', 'Play', 100, 2250],
        ['start', '2004', 'Play', 250, 2400],
      ]);
      expect(totals(plan)).toEqual([6, 2250, 2650]);
    });

    it('Movie to Watch TV: a Switched step first defers the whole stop sequence', () => {
      const plan = simulateTransition('1003', '1001', activities, devices);
      expect(rows(plan)).toEqual([
        ['handover', 0],
        ['command', '2003', 'PowerToggle', 250, 0],
        ['command', '2004', 'Play', 0, 250],
        ['delay', '0', '', 50, 250],
        ['command', '2002', 'PowerToggle', 250, 300],
        ['delay', '0', '', 2000, 550],
        ['command', '2001', 'PowerOn', 250, 2550],
        ['delay', '0', '', 1500, 2800],
        ['command', '2001', 'Input HDMI 1', 250, 4300],
        ['switched', 4550],
      ]);
      expect(deferred(plan)).toEqual([
        ['stop', '2003', 'PowerToggle', 250, 200],
        ['start', '2004', 'Play', 100, 4550],
        ['start', '2004', 'Play', 250, 4700],
      ]);
      expect(totals(plan)).toEqual([11, 4550, 4950]);
    });

    it('Power off to Watch TV runs the Power off entry stop sequence', () => {
      const plan = simulateTransition('-1', '1001', [...activities, powerOffEntry], devices);
      expect(rows(plan).slice(0, 3)).toEqual([
        ['delay', '0', '', 120, 0],
        ['command', '2004', 'Play', 0, 120],
        ['delay', '0', '', 50, 120],
      ]);
      expect(totals(plan)).toEqual([10, 4420, 4820]);
    });

    it('Watch TV to Power off turns the devices off, last first', () => {
      const plan = simulateTransition('1001', '-1', activities, devices);
      expect(rows(plan)).toEqual([
        ['command', '2002', 'KEY_ENTER', 300, 0],
        ['handover', 300],
        ['command', '2002', 'PowerToggle', 250, 300],
        ['command', '2004', 'Play', 600, 550],
        ['command', '2001', 'PowerOff', 500, 1150],
        ['switched', 1650],
      ]);
      expect(totals(plan)).toEqual([5, 1650, 1650]);
    });
  });

  it('names each step phase and the device a power phase is for', () => {
    const plan = simulateTransition('1003', '1001', activities, devices);
    const phases = plan?.timeline.flatMap((entry) =>
      entry.kind === 'command' || entry.kind === 'delay'
        ? [[entry.phase, entry.phaseDevice ?? null]]
        : [],
    );
    expect(phases).toEqual([
      ['power-off', '2003'],
      ['power-on', '2004'],
      ['power-on', '2004'],
      ['power-on', '2002'],
      ['warmup', null],
      ['enter', null],
      ['enter', null],
      ['enter', null],
    ]);
    expect(simulateTransition('1001', '1002', activities, devices)?.timeline[0]).toMatchObject({
      phase: 'exit',
    });
  });

  it('Power off without its entry has no steps of its own', () => {
    const plan = simulateTransition('-1', '1004', activities, devices);
    expect(plan?.from).toMatchObject({ id: '-1', deviceIds: [] });
    expect(rows(plan)).toEqual([['switched', 0]]);
    expect(totals(plan)).toEqual([0, 0, 0]);
  });

  it('an unknown activity has no devices and no steps', () => {
    const plan = simulateTransition('4242', '1004', activities, devices);
    expect(plan?.from).toBeNull();
    expect(rows(plan)).toEqual([['switched', 0]]);
  });

  it('waits the warm-up of the slowest device turned on, past those the start sequence turns on', () => {
    const both = activity({ deviceIds: ['2001', '2004'] });
    expect(rows(simulateTransition('1004', '1100', [empty, both], devices))).toEqual([
      ['command', '2001', 'PowerOn', 500, 0],
      ['command', '2004', 'Play', 0, 500],
      ['delay', '0', '', 50, 500],
      ['delay', '0', '', 2000, 550],
      ['switched', 2550],
    ]);
    // Watch TV turns the TV on itself: its 1.5 s warm-up is not counted, nor sent twice.
    const tvOnly = activity({
      deviceIds: ['2001'],
      startSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOn' }],
    });
    expect(rows(simulateTransition('1004', '1100', [empty, tvOnly], devices))).toEqual([
      ['command', '2001', 'PowerOn', 250, 0],
      ['switched', 250],
    ]);
  });

  it('counts the warm-up of a device that has no power command', () => {
    const [, , , receiver] = inventoryFixture.devices;
    const bare: Device[] = [{ ...receiver, powerOnDelay: 800 }];
    const plan = simulateTransition(
      '1004',
      '1100',
      [empty, activity({ deviceIds: ['2004'] })],
      bare,
    );
    expect(rows(plan)).toEqual([
      ['delay', '0', '', 800, 0],
      ['switched', 800],
    ]);
  });

  it('turns off with the delay between devices or 250 ms, and on with it even when 0', () => {
    const projector = { ...devices[2]!, interDeviceDelay: 0 };
    const withProjector = [devices[0]!, projector];
    expect(rows(simulateTransition('1003', '1004', [movie, empty], withProjector))[1]).toEqual([
      'command',
      '2003',
      'PowerToggle',
      250,
      0,
    ]);
    // Movie turns the projector on in its start tail: an activity that does not.
    const beam = activity({ deviceIds: ['2003'] });
    expect(rows(simulateTransition('1004', '1100', [beam, empty], withProjector))[0]).toEqual([
      'command',
      '2003',
      'PowerToggle',
      0,
      0,
    ]);
  });

  it('leaves alone the devices that stay on and the ids no device has', () => {
    const plan = simulateTransition('1004', '1002', activities, devices);
    const powered = plan?.timeline.flatMap((entry) =>
      'phaseDevice' in entry ? [entry.phaseDevice] : [],
    );
    // 2005 is always on and 2999 is no device: only the receiver and the player go on.
    expect(new Set(powered)).toEqual(new Set(['2004']));
    expect(rows(plan)[0]).toEqual(['command', '2004', 'Play', 0, 0]);
  });

  it('times delays and commands without their delay at 50 and 250 ms', () => {
    const steps = activity({
      startSequence: [
        { type: 'Delay', deviceId: '0', command: '' },
        { type: 'Command', deviceId: '2999', command: 'Up' },
        { type: 'Command', deviceId: '2999', command: 'Down', delay: 30 },
        // The Hub reads a step with a delay and no command as a wait (config_sanitize.c).
        { type: 'Command', deviceId: '0', command: '', delay: 80 },
      ],
    });
    expect(rows(simulateTransition('1004', '1100', [empty, steps], devices))).toEqual([
      ['delay', '0', '', 50, 0],
      ['command', '2999', 'Up', 250, 50],
      ['command', '2999', 'Down', 30, 300],
      ['delay', '0', '', 80, 330],
      ['switched', 410],
    ]);
  });

  it('reads the sequences older files store as text', () => {
    const text = activity({
      startSequence: 'Command|2999|Up|0\nSwitched|0|Switched|0\nDelay|0|300\nCommand|2999|Down|0',
    });
    const plan = simulateTransition('1004', '1100', [empty, text], devices);
    expect(rows(plan)).toEqual([
      ['command', '2999', 'Up', 250, 0],
      ['switched', 250],
    ]);
    expect(deferred(plan)).toEqual([['start', '2999', 'Down', 250, 550]]);
    expect(totals(plan)).toEqual([2, 250, 800]);
  });

  it('defers only the commands after the first Switched step', () => {
    const twice = activity({
      startSequence: [
        { type: 'Switched', deviceId: '0', command: 'Switched' },
        { type: 'Delay', deviceId: '0', command: '', delay: 100 },
        { type: 'Switched', deviceId: '0', command: 'Switched' },
      ],
    });
    const plan = simulateTransition('1004', '1100', [empty, twice], devices);
    expect(rows(plan)).toEqual([['switched', 0]]);
    expect(deferred(plan)).toEqual([['start', '0', 'Switched', 250, 100]]);
  });

  it('starts a deferred stop tail at the handover and ends at the last deferred step', () => {
    const plan = simulateTransition('1003', '1004', [movie, empty], devices);
    expect(rows(plan)).toEqual([
      ['handover', 0],
      ['command', '2003', 'PowerToggle', 250, 0],
      ['switched', 250],
    ]);
    expect(deferred(plan)).toEqual([['stop', '2003', 'PowerToggle', 250, 200]]);
    expect(totals(plan)).toEqual([2, 250, 450]);
  });
});
