import { POWER_OFF_ID } from '../../lib/services/activities';
import { powerCommands } from '../../lib/services/devices';
import type { Activity, ActivityStep, Device } from '../../lib/services/types';
import { activityDeviceIds, isPowerStep, MAX_HOLD_MS, readSequence, stepKind } from './sequence';
import { stepRules, type StepRule } from './step-rules';

/**
 * The transition preview (docs/UI_INVENTORY.md 6.16): the steps a switch from one activity to
 * another sends, with their times, worked out in the client by the rules of the Hub's own plan
 * (`orch_build_steps()`, payload/source/orchestrator_queue.c). The Hub plans only from the running
 * activity (`dry_run`, docs/API.md 4.3); this works for any pair, also while another one runs.
 *
 * Left out, as the hint says: Home Assistant devices, which the Hub switches by command class; the
 * step that closes a departing Bluetooth device's link; and the devices a single power command has
 * just switched, which the Hub then neither switches again nor waits for in full. An `If` step is
 * one entry without a time: the Hub picks its branch only when it gets there.
 */

/** A command step without its delay takes this long. */
export const COMMAND_MS = 250;
/** A Delay step without its delay waits this long. */
export const DELAY_STEP_MS = 50;
/** The delay between devices, and the warm-up, of a device that stores none (config_store.c). */
export const INTER_DEVICE_MS = 500;
export const POWER_ON_DELAY_MS = 1500;

export type SimPhase = 'exit' | 'power-off' | 'power-on' | 'warmup' | 'enter';

/** One step of the main queue, from `start` ms: its key held `hold` ms, then its `delay` ms. */
export interface SimStep {
  kind: 'command' | 'delay' | 'if';
  phase: SimPhase;
  /** The device a power phase turns off or on. */
  phaseDevice?: string;
  deviceId: string;
  command: string;
  start: number;
  delay: number;
  hold: number;
  /** What it waits for and what its failure does; left out for a step without rules. */
  rules?: StepRule[];
  /** What the device's state has to show, for a step with the rule `verified`. */
  condition?: string;
}

/** Where the leaving activity counts as stopped (its stop `Switched` step), and the switch point. */
export type SimMarker = { kind: 'handover'; start: number } | { kind: 'switched'; start: number };

export type SimEntry = SimStep | SimMarker;

/** A step after a `Switched` step: it runs in the background, from `at` ms. */
export interface SimDeferred {
  kind: 'command' | 'if';
  source: 'stop' | 'start';
  deviceId: string;
  command: string;
  at: number;
  delay: number;
  hold: number;
  rules?: StepRule[];
  condition?: string;
}

export interface TransitionPlan {
  from: Activity | null;
  to: Activity | null;
  /** The main queue in order, with the handover (when the stop sequence has one) and the switch. */
  timeline: SimEntry[];
  deferred: SimDeferred[];
  /** When the remote and the app show the new activity. */
  switchedAt: number;
  /** When the last deferred step has been sent. */
  endAt: number;
  /** The steps sent or waited on, markers aside. */
  stepCount: number;
}

type Timing = Pick<SimStep, 'kind' | 'delay' | 'hold'>;

/** How long a step takes, as the Hub queues it (`append_orch_step()`): a Bluetooth key is a tap. */
function timed(step: ActivityStep): Timing {
  if (stepKind(step) === 'if') return { kind: 'if', delay: 0, hold: 0 };
  const delay = step.delay ?? 0;
  if (stepKind(step) === 'delay') return { kind: 'delay', delay: delay || DELAY_STEP_MS, hold: 0 };
  const held = step.type.toLowerCase() === 'btcommand' ? 0 : (step.hold ?? 0);
  const hold = Math.min(Math.max(held, 0), MAX_HOLD_MS);
  return { kind: 'command', delay: delay > 0 ? delay : COMMAND_MS, hold };
}

/** The steps before the first `Switched` step, and those after it (null without one). */
function splitAtSwitched(steps: ActivityStep[]): [ActivityStep[], ActivityStep[] | null] {
  const at = steps.findIndex((step) => stepKind(step) === 'switched');
  return at < 0 ? [steps, null] : [steps.slice(0, at), steps.slice(at + 1)];
}

/**
 * The devices the Hub switches for an activity: those it lists, then those its start sequence
 * names. Power off has none, even when it is configured with devices of its own.
 */
function switchedDevices(id: string, activity: Activity | null): string[] {
  if (!activity || id === POWER_OFF_ID) return [];
  return activityDeviceIds(activity, ['startSequence']);
}

/**
 * What switching from `fromId` to `toId` (`"-1"` for Power off) sends, as `orch_build_steps()`
 * builds it: the stop sequence up to its `Switched` step; power off of the devices the target does
 * not use, in the leaving activity's order, unless its stop sequence powers them off; power on of
 * those it adds, unless its start sequence powers them on; the longest warm-up of those; the start
 * sequence up to its `Switched` step, then the switch. The steps after each `Switched` step run in
 * the background, from the handover and from the switch. The power commands both sequences send to
 * a device both activities use are left out. Null when both are the same activity.
 */
export function simulateTransition(
  fromId: string,
  toId: string,
  activities: readonly Activity[],
  devices: readonly Device[],
): TransitionPlan | null {
  if (fromId === toId) return null;
  const find = (id: string): Activity | null =>
    activities.find((activity) => String(activity.id) === id) ?? null;
  const from = find(fromId);
  const to = find(toId);
  const fromIds = switchedDevices(fromId, from);
  const toIds = switchedDevices(toId, to);
  const stop = readSequence(from?.stopSequence);
  const start = readSequence(to?.startSequence);
  const device = (id: string): Device | undefined => devices.find((each) => each.id === id);

  /** `shared_device_power_step()`: a power step for a device both activities switch. */
  const shared = (step: ActivityStep, on: boolean): boolean => {
    const id = String(step.deviceId ?? '');
    return id !== '' && fromIds.includes(id) && toIds.includes(id) && isPowerStep(step, id, on);
  };

  const rulesOf = (
    step: ActivityStep,
    deviceId: string,
    powerSteps = false,
  ): Pick<SimStep, 'rules' | 'condition'> => {
    const rules = stepRules(step, device(deviceId), powerSteps);
    const condition = rules.includes('verified') ? step.verify?.condition : undefined;
    return { ...(rules.length > 0 && { rules }), ...(condition && { condition }) };
  };

  const timeline: SimEntry[] = [];
  const deferred: SimDeferred[] = [];
  let now = 0;
  const push = (step: ActivityStep, timing: Timing, phase: SimPhase, powered?: Device): void => {
    const deviceId = powered?.id ?? String(step.deviceId ?? '');
    timeline.push({
      ...timing,
      phase,
      ...(powered && { phaseDevice: powered.id }),
      deviceId,
      command: step.command ?? '',
      start: now,
      ...rulesOf(step, deviceId, powered !== undefined),
    });
    now += timing.delay + timing.hold;
  };
  /** A sequence's tail from `base`: its commands at their times; its delays only add time. */
  const defer = (steps: ActivityStep[], source: SimDeferred['source'], base: number): void => {
    const on = source === 'start';
    let offset = 0;
    for (const step of steps) {
      const { kind, delay, hold } = timed(step);
      if (kind === 'delay') offset += delay;
      // A second Switched step marks nothing: the Hub queues it as a step that sends nothing.
      else if (stepKind(step) !== 'switched' && !shared(step, on)) {
        const deviceId = String(step.deviceId ?? '');
        deferred.push({
          kind,
          source,
          deviceId,
          command: step.command ?? '',
          at: base + offset,
          delay,
          hold,
          ...rulesOf(step, deviceId),
        });
        offset += delay + hold;
      }
    }
  };

  const [stopHead, stopTail] = splitAtSwitched(stop);
  for (const step of stopHead) if (!shared(step, false)) push(step, timed(step), 'exit');
  if (stopTail) {
    timeline.push({ kind: 'handover', start: now });
    defer(stopTail, 'stop', now);
  }

  /** `append_device_power()`: the device's power sequence, else its power command. */
  const power = (powered: Device, on: boolean): void => {
    const phase = on ? 'power-on' : 'power-off';
    const sequence = readSequence(on ? powered.powerOnSequence : powered.powerOffSequence);
    if (sequence.length > 0) {
      for (const step of sequence) push(step, timed(step), phase, powered);
      return;
    }
    const commands = powerCommands(powered);
    const command = (on ? commands.on : commands.off) ?? commands.toggle;
    if (!command) return;
    const gap = powered.interDeviceDelay ?? INTER_DEVICE_MS;
    const timing: Timing = { kind: 'command', delay: gap > 0 ? gap : COMMAND_MS, hold: 0 };
    push({ type: 'Command', deviceId: powered.id, command: command.name }, timing, phase, powered);
  };

  for (const id of fromIds) {
    const leaving = device(id);
    if (!leaving || leaving.isPowerAlwaysOn || toIds.includes(id)) continue;
    if (stop.some((step) => isPowerStep(step, id, false))) continue;
    power(leaving, false);
  }

  let warmup = 0;
  for (const id of toIds) {
    const entering = device(id);
    if (!entering || entering.isPowerAlwaysOn || fromIds.includes(id)) continue;
    if (start.some((step) => isPowerStep(step, id, true))) continue;
    power(entering, true);
    warmup = Math.max(warmup, entering.powerOnDelay ?? POWER_ON_DELAY_MS);
  }
  if (warmup > 0) {
    const timing: Timing = { kind: 'delay', delay: warmup, hold: 0 };
    push({ type: 'Delay', deviceId: '0', command: '' }, timing, 'warmup');
  }

  const [startHead, startTail] = splitAtSwitched(start);
  for (const step of startHead) if (!shared(step, true)) push(step, timed(step), 'enter');
  const switchedAt = now;
  timeline.push({ kind: 'switched', start: switchedAt });
  if (startTail) defer(startTail, 'start', switchedAt);

  const steps = timeline.filter((entry) => entry.kind !== 'handover' && entry.kind !== 'switched');
  return {
    from,
    to,
    timeline,
    deferred,
    switchedAt,
    endAt: Math.max(switchedAt, ...deferred.map(({ at, delay }) => at + delay)),
    stepCount: steps.length + deferred.length,
  };
}
