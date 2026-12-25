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

/**
 * The main queue as `[kind, deviceId, command, delay, hold, start]`, a wait as
 * `[kind, delay, start]`, markers as `[kind, start]`.
 */
function rows(plan: TransitionPlan | null): unknown[] {
  return (plan?.timeline ?? []).map((entry) => {
    if (entry.kind === 'handover' || entry.kind === 'switched') return [entry.kind, entry.start];
    if (entry.kind === 'delay') return [entry.kind, entry.delay, entry.start];
    return [entry.kind, entry.deviceId, entry.command, entry.delay, entry.hold, entry.start];
  });
}

const deferred = (plan: TransitionPlan | null): unknown[] =>
  (plan?.deferred ?? []).map(({ source, deviceId, command, delay, hold, at }) => [
    source,
    deviceId,
    command,
    delay,
    hold,
    at,
  ]);

const totals = (plan: TransitionPlan | null): unknown[] => [
  plan?.stepCount,
  plan?.switchedAt,
  plan?.endAt,
];

/** The devices a power phase turns off or on, in order. */
const powered = (plan: TransitionPlan | null): unknown[] =>
  (plan?.timeline ?? []).flatMap((entry) =>
    'phase' in entry && entry.phaseDevice ? [[entry.phase, entry.phaseDevice]] : [],
  );

const activity = (fields: Partial<Activity>): Activity => ({ ...empty, id: '1100', ...fields });

describe('simulateTransition', () => {
  it('has nothing to do when from and to are the same activity', () => {
    expect(simulateTransition('1001', '1001', activities, devices)).toBeNull();
    expect(simulateTransition('-1', '-1', activities, devices)).toBeNull();
  });

  // The plans below are what the Hub's orch_build_steps() (payload/source/orchestrator_queue.c)
  // builds for the same activities and devices: they were taken by running it natively on these
  // fixtures, and this module was compared with it on every pair of them, with and without the
  // Power off entry.
  describe('gives the Hub plans', () => {
    it('Watch TV to Listen to Music: the TV powered off by the stop tail, the receiver kept', () => {
      const plan = simulateTransition('1001', '1002', activities, devices);
      expect(rows(plan)).toEqual([
        ['command', '2002', 'KEY_ENTER', 300, 0, 0],
        ['handover', 300],
        ['command', '2002', 'PowerToggle', 250, 0, 300],
        ['delay', 700, 550],
        ['command', '2004', 'Play', 400, 0, 1250],
        ['switched', 1650],
      ]);
      expect(deferred(plan)).toEqual([['stop', '2001', 'PowerOff', 250, 0, 300]]);
      expect(totals(plan)).toEqual([5, 1650, 1650]);
    });

    it('Listen to Music to Watch TV: the player off, the start tail after the switch', () => {
      const plan = simulateTransition('1002', '1001', activities, devices);
      expect(rows(plan)).toEqual([
        ['command', '2004', 'Play', 250, 0, 0],
        ['command', '2002', 'PowerToggle', 500, 0, 250],
        ['command', '2001', 'PowerOn', 250, 0, 750],
        ['delay', 1500, 1000],
        ['command', '2001', 'Input HDMI 1', 250, 400, 2500],
        ['switched', 3150],
      ]);
      expect(deferred(plan)).toEqual([['start', '2004', 'Play', 100, 0, 3150]]);
      expect(totals(plan)).toEqual([6, 3150, 3250]);
    });

    it('Movie to Watch TV: a Switched step first defers the whole stop sequence', () => {
      const plan = simulateTransition('1003', '1001', activities, devices);
      expect(rows(plan)).toEqual([
        ['handover', 0],
        ['command', '2001', 'PowerOn', 250, 0, 0],
        ['delay', 1500, 250],
        ['command', '2001', 'Input HDMI 1', 250, 400, 1750],
        ['switched', 2400],
      ]);
      expect(deferred(plan)).toEqual([
        ['stop', '2003', 'PowerToggle', 250, 0, 200],
        ['start', '2004', 'Play', 100, 0, 2400],
        ['start', '2004', 'PowerOn', 250, 0, 2550],
      ]);
      expect(totals(plan)).toEqual([6, 2400, 2800]);
    });

    it('Power off to Game: the entry stop sequence, then each device on, in order', () => {
      const plan = simulateTransition('-1', '1005', [powerOffEntry, ...activities], devices);
      expect(rows(plan)).toEqual([
        ['delay', 120, 0],
        ['command', '2003', 'PowerToggle', 250, 0, 120],
        ['command', '2001', 'PowerOn', 500, 0, 370],
        ['delay', 1500, 870],
        ['switched', 2370],
      ]);
      expect(totals(plan)).toEqual([4, 2370, 2370]);
    });

    it('Game to Power off: each device off in order, then the entry start sequence', () => {
      const plan = simulateTransition('1005', '-1', [powerOffEntry, ...activities], devices);
      expect(rows(plan)).toEqual([
        ['command', '2003', 'PowerOff', 250, 0, 0],
        ['command', '2001', 'PowerOff', 500, 0, 250],
        ['command', '2005', 'Toggle', 250, 0, 750],
        ['switched', 1000],
      ]);
      expect(totals(plan)).toEqual([3, 1000, 1000]);
    });
  });

  it('names each step phase and the device a power phase is for', () => {
    const plan = simulateTransition('1001', '1005', activities, devices);
    const phases = plan?.timeline.flatMap((entry) =>
      entry.kind === 'command' || entry.kind === 'delay'
        ? [[entry.phase, entry.phaseDevice ?? null]]
        : [],
    );
    expect(phases).toEqual([
      ['exit', null],
      ['power-off', '2004'],
      ['power-on', '2003'],
    ]);
    expect(simulateTransition('1004', '1005', activities, devices)?.timeline[2]).toMatchObject({
      phase: 'warmup',
    });
    expect(simulateTransition('1004', '1001', activities, devices)?.timeline[0]).toMatchObject({
      phase: 'enter',
    });
  });

  it('does not power off again a device the stop sequence powers off', () => {
    // Watch TV's stop tail sends the TV's PowerOff: the power off phase leaves the TV alone.
    expect(powered(simulateTransition('1001', '1004', activities, devices))).toEqual([
      ['power-off', '2004'],
    ]);
    const toggled = activity({
      deviceIds: ['2003'],
      stopSequence: [{ type: 'Command', deviceId: '2003', command: 'powertoggle' }],
    });
    expect(powered(simulateTransition('1100', '1004', [toggled, empty], devices))).toEqual([]);
  });

  it('leaves out the power steps both sequences send to a device both activities use', () => {
    // The receiver: Listen to Music's PowerOn and PowerOff, and Watch TV's PowerOn in its tail.
    const sent = (plan: TransitionPlan | null): string[] => [
      ...(plan?.timeline ?? []).flatMap((entry) =>
        'command' in entry && entry.deviceId === '2004' ? [entry.command] : [],
      ),
      ...(plan?.deferred ?? []).flatMap((step) => (step.deviceId === '2004' ? [step.command] : [])),
    ];
    expect(sent(simulateTransition('1001', '1002', activities, devices))).toEqual(['Play']);
    expect(sent(simulateTransition('1002', '1001', activities, devices))).toEqual(['Play', 'Play']);
    // From Empty the receiver is not shared: Listen to Music powers it on itself.
    expect(sent(simulateTransition('1004', '1002', activities, devices))).toEqual([
      'PowerOn',
      'Play',
    ]);
  });

  it('takes the discrete power command before the toggle, wherever it is listed', () => {
    // The projector lists PowerToggle first: it turns on by it, but off by PowerOff.
    expect(rows(simulateTransition('1004', '1005', activities, devices))[0]).toEqual([
      'command',
      '2003',
      'PowerToggle',
      250,
      0,
      0,
    ]);
    expect(rows(simulateTransition('1005', '1004', activities, devices))[0]).toEqual([
      'command',
      '2003',
      'PowerOff',
      250,
      0,
      0,
    ]);
  });

  it('powers the devices off and on in the order the activity lists them', () => {
    expect(powered(simulateTransition('1005', '1004', activities, devices))).toEqual([
      ['power-off', '2003'],
      ['power-off', '2001'],
    ]);
    const reversed = activity({ deviceIds: ['2001', '2003'] });
    expect(powered(simulateTransition('1004', '1100', [empty, reversed], devices))).toEqual([
      ['power-on', '2001'],
      ['power-on', '2003'],
    ]);
  });

  it('times a power command by the delay between devices: 500 ms unstored, 250 ms when 0', () => {
    const [, player] = devices;
    const media = activity({ deviceIds: ['2002'] });
    expect(rows(simulateTransition('1100', '1004', [media, empty], devices))[0]).toEqual([
      'command',
      '2002',
      'PowerToggle',
      500,
      0,
      0,
    ]);
    const quick: Device[] = [{ ...player!, interDeviceDelay: 0 }];
    expect(rows(simulateTransition('1100', '1004', [media, empty], quick))[0]).toEqual([
      'command',
      '2002',
      'PowerToggle',
      250,
      0,
      0,
    ]);
  });

  it('sends a power sequence to its device, each step timed as in an activity', () => {
    const receiverOnly = activity({ deviceIds: ['2004'] });
    expect(rows(simulateTransition('1004', '1100', [empty, receiverOnly], devices))).toEqual([
      ['command', '2004', 'Play', 250, 300, 0],
      ['delay', 50, 550],
      ['delay', 2000, 600],
      ['switched', 2600],
    ]);
    // Its power-off step names the TV, yet goes to the receiver.
    expect(rows(simulateTransition('1100', '1004', [receiverOnly, empty], devices))[0]).toEqual([
      'command',
      '2004',
      'Play',
      600,
      0,
      0,
    ]);
  });

  it('adds the hold of a step, at most 10 s, and none for a Bluetooth key', () => {
    const held = activity({
      startSequence: [
        { type: 'Command', deviceId: '2999', command: 'Up', delay: 100, hold: 60000 },
        { type: 'BTCommand', deviceId: '2999', command: 'Home', hold: 800 },
        { type: 'Switched', deviceId: '0', command: 'Switched' },
        { type: 'Command', deviceId: '2999', command: 'Down', hold: 700 },
        { type: 'Command', deviceId: '2999', command: 'Left' },
      ],
    });
    const plan = simulateTransition('1004', '1100', [empty, held], devices);
    expect(rows(plan)).toEqual([
      ['command', '2999', 'Up', 100, 10000, 0],
      ['command', '2999', 'Home', 250, 0, 10100],
      ['switched', 10350],
    ]);
    // A held tail step delays the next one; the end counts the last one's delay only.
    expect(deferred(plan)).toEqual([
      ['start', '2999', 'Down', 250, 700, 10350],
      ['start', '2999', 'Left', 250, 0, 11300],
    ]);
    expect(plan?.endAt).toBe(11550);
  });

  it('does not count the devices of the Power off entry', () => {
    // The entry lists the projector: it is still powered on and off.
    const withEntry = [powerOffEntry, ...activities];
    expect(powered(simulateTransition('-1', '1005', withEntry, devices))).toEqual([
      ['power-on', '2003'],
      ['power-on', '2001'],
    ]);
    expect(powered(simulateTransition('1005', '-1', withEntry, devices))).toEqual([
      ['power-off', '2003'],
      ['power-off', '2001'],
    ]);
  });

  it('counts as its devices those it lists and those its start sequence names, not its stop', () => {
    // Watch TV's stop sequence names the media player: it is not powered off.
    expect(powered(simulateTransition('1001', '-1', activities, devices))).toEqual([
      ['power-off', '2004'],
    ]);
    const named = activity({
      startSequence: [{ type: 'Command', deviceId: '2003', command: 'Up' }],
    });
    expect(powered(simulateTransition('1004', '1100', [empty, named], devices))).toEqual([
      ['power-on', '2003'],
    ]);
  });

  it('waits the warm-up of the slowest device turned on, past those the start sequence turns on', () => {
    const both = activity({ deviceIds: ['2003', '2002'] });
    expect(rows(simulateTransition('1004', '1100', [empty, both], devices))).toEqual([
      ['command', '2003', 'PowerToggle', 250, 0, 0],
      ['command', '2002', 'PowerToggle', 500, 0, 250],
      // The media player stores no warm-up: the Hub's 1.5 s, the projector's is 0.
      ['delay', 1500, 750],
      ['switched', 2250],
    ]);
    // An activity that turns the TV on itself: its 1.5 s warm-up is not counted, nor sent twice.
    const tvOnly = activity({
      deviceIds: ['2001'],
      startSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOn' }],
    });
    expect(rows(simulateTransition('1004', '1100', [empty, tvOnly], devices))).toEqual([
      ['command', '2001', 'PowerOn', 250, 0, 0],
      ['switched', 250],
    ]);
  });

  it('counts the warm-up of a device that has no power command', () => {
    const [, , , receiver] = inventoryFixture.devices;
    const bare: Device[] = [{ ...receiver!, powerOnDelay: 800 }];
    const plan = simulateTransition(
      '1004',
      '1100',
      [empty, activity({ deviceIds: ['2004'] })],
      bare,
    );
    expect(rows(plan)).toEqual([
      ['delay', 800, 0],
      ['switched', 800],
    ]);
  });

  it('leaves alone the devices that stay on and the ids no device has', () => {
    const lampAndUnknown = activity({ deviceIds: ['2005', '2999'] });
    const plan = simulateTransition('1004', '1100', [empty, lampAndUnknown], devices);
    expect(rows(plan)).toEqual([['switched', 0]]);
    expect(rows(simulateTransition('1100', '1004', [empty, lampAndUnknown], devices))).toEqual([
      ['switched', 0],
    ]);
  });

  it('Power off without its entry, and an unknown activity, have no steps of their own', () => {
    const plan = simulateTransition('-1', '1004', activities, devices);
    expect(plan?.from).toBeNull();
    expect(rows(plan)).toEqual([['switched', 0]]);
    expect(totals(plan)).toEqual([0, 0, 0]);
    expect(rows(simulateTransition('4242', '1004', activities, devices))).toEqual([
      ['switched', 0],
    ]);
    expect(rows(simulateTransition('1004', '4242', activities, devices))).toEqual([
      ['switched', 0],
    ]);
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
      ['delay', 50, 0],
      ['command', '2999', 'Up', 250, 0, 50],
      ['command', '2999', 'Down', 30, 0, 300],
      ['delay', 80, 330],
      ['switched', 410],
    ]);
  });

  it('reads the sequences older files store as text', () => {
    const text = activity({
      startSequence: 'Command|2999|Up|0\nSwitched|0|Switched|0\nDelay|0|300\nCommand|2999|Down|0',
    });
    const plan = simulateTransition('1004', '1100', [empty, text], devices);
    expect(rows(plan)).toEqual([
      ['command', '2999', 'Up', 250, 0, 0],
      ['switched', 250],
    ]);
    expect(deferred(plan)).toEqual([['start', '2999', 'Down', 250, 0, 550]]);
    expect(totals(plan)).toEqual([2, 250, 800]);
  });

  it('defers the commands after the first Switched step; a second one sends nothing', () => {
    const twice = activity({
      startSequence: [
        { type: 'Switched', deviceId: '0', command: 'Switched' },
        { type: 'Delay', deviceId: '0', command: '', delay: 100 },
        { type: 'Switched', deviceId: '0', command: 'Switched' },
        { type: 'Command', deviceId: '2999', command: 'Up' },
      ],
    });
    const plan = simulateTransition('1004', '1100', [empty, twice], devices);
    expect(rows(plan)).toEqual([['switched', 0]]);
    expect(deferred(plan)).toEqual([['start', '2999', 'Up', 250, 0, 100]]);
  });

  it('has one entry without a time for an If step, and turns on the devices of its branches', () => {
    const condition = {
      type: 'If',
      when: { deviceId: '1', is: 'on' },
      then: [{ type: 'Command', deviceId: String(devices[0]!.id), command: 'Play' }],
      else: [],
    };
    const to = activity({ startSequence: [condition, { type: 'Switched' }, condition] });
    const plan = simulateTransition('-1', '1100', [to], devices);
    expect(plan?.timeline.filter(({ kind }) => kind === 'if')).toMatchObject([
      { phase: 'enter', delay: 0, hold: 0, start: plan?.switchedAt },
    ]);
    expect(plan?.deferred).toMatchObject([{ kind: 'if', at: plan?.switchedAt, delay: 0 }]);
    expect(plan?.endAt).toBe(plan?.switchedAt);
    expect(powered(plan)).toContainEqual(['power-on', String(devices[0]!.id)]);
  });

  it('starts a deferred stop tail at the handover and ends at the last deferred step', () => {
    const plan = simulateTransition('1003', '1004', [movie, empty], devices);
    expect(rows(plan)).toEqual([
      ['handover', 0],
      ['switched', 0],
    ]);
    expect(deferred(plan)).toEqual([['stop', '2003', 'PowerToggle', 250, 0, 200]]);
    expect(totals(plan)).toEqual([1, 0, 450]);
  });

  it('knows the device’s own power steps, where a toggle in a sequence is sent again', () => {
    const wake = { type: 'Command', deviceId: '9', command: 'Wake', on_fail: 'retry' };
    const macroSteps = [{ type: 'command' as const, command: 'PowerToggle' }];
    const box: Device = {
      id: '9',
      name: 'Box',
      type: 'IR',
      stateSource: 'probe',
      commands: ['PowerToggle', { name: 'Wake', transport: 'macro', macroSteps }],
      powerOnSequence: [wake],
    };
    const play = activity({ devices: ['9'], startSequence: [wake] });
    const plan = simulateTransition('1004', '1100', [empty, play], [box]);
    const rules = (plan?.timeline ?? []).flatMap((entry) =>
      entry.kind === 'command' ? [[entry.phase, entry.rules]] : [],
    );
    expect(rules).toEqual([
      ['power-on', ['retry']],
      ['enter', undefined],
    ]);
  });
});
