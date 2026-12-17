import { POWER_OFF_ID } from '../../lib/services/activities';
import { commandOf, POWER_NAMES } from '../../lib/services/devices';
import type { Activity, ActivityStep, Device } from '../../lib/services/types';
import { activityDeviceIds, readSequence, stepKind, stepUsesCommand } from './sequence';

/**
 * The legacy transition simulator (`simulateActivityTransition`, docs/UI_INVENTORY.md 6.16): the
 * steps a switch from one activity to another would send, with their times, worked out in the
 * client from the stored activities and devices. It shows the legacy client's reading of the
 * engine, not the Hub's own plan (`dry_run`, docs/API.md 4.3), so it works for any pair of
 * activities, also while another one runs.
 */

/** A command step without its delay takes this long. */
export const COMMAND_MS = 250;
/** A Delay step without its delay waits this long, as in the legacy simulator. */
export const DELAY_STEP_MS = 50;

export type SimPhase = 'exit' | 'power-off' | 'power-on' | 'warmup' | 'enter';

/** One step of the main queue, from `start` ms for `delay` ms. */
export interface SimStep {
  kind: 'command' | 'delay';
  phase: SimPhase;
  /** The device a power phase turns off or on. */
  phaseDevice?: string;
  deviceId: string;
  command: string;
  start: number;
  delay: number;
}

/** Where the leaving activity counts as stopped (its stop `Switched` step), and the switch point. */
export type SimMarker = { kind: 'handover'; start: number } | { kind: 'switched'; start: number };

export type SimEntry = SimStep | SimMarker;

/** A step after a `Switched` step: it runs in the background, from `at` ms. */
export interface SimDeferred {
  source: 'stop' | 'start';
  deviceId: string;
  command: string;
  at: number;
  delay: number;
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

const POWER_OFF: Activity = {
  id: POWER_OFF_ID,
  name: 'PowerOff',
  order: 0,
  deviceIds: [],
  startSequence: [],
  stopSequence: [],
};

/** A listed activity; Power off without its entry in the list has no sequences. */
function findActivity(activities: readonly Activity[], id: string): Activity | null {
  return (
    activities.find((activity) => String(activity.id) === id) ??
    (id === POWER_OFF_ID ? POWER_OFF : null)
  );
}

/** How long a step takes: `commandMs` for a command without its delay. */
function timed(step: ActivityStep, commandMs: number): Pick<SimStep, 'kind' | 'delay'> {
  const delay = step.delay ?? 0;
  if (stepKind(step) === 'delay') return { kind: 'delay', delay: delay || DELAY_STEP_MS };
  return { kind: 'command', delay: delay > 0 ? delay : commandMs };
}

/** The steps before the first `Switched` step, and those after it (null without one). */
function splitAtSwitched(steps: ActivityStep[]): [ActivityStep[], ActivityStep[] | null] {
  const at = steps.findIndex((step) => stepKind(step) === 'switched');
  return at < 0 ? [steps, null] : [steps.slice(0, at), steps.slice(at + 1)];
}

/** A sequence's tail: its commands, each at its time from `base`; its delays only add time. */
function deferredTail(
  steps: ActivityStep[],
  source: SimDeferred['source'],
  base: number,
): SimDeferred[] {
  let offset = 0;
  const out: SimDeferred[] = [];
  for (const step of steps) {
    const { kind, delay } = timed(step, COMMAND_MS);
    if (kind === 'command') {
      out.push({
        source,
        deviceId: String(step.deviceId ?? ''),
        command: step.command ?? '',
        at: base + offset,
        delay,
      });
    }
    offset += delay;
  }
  return out;
}

/** A device's power sequence, else its first command of those names, else nothing. */
function powerSteps(device: Device, sequence: ActivityStep[], names: string[]): ActivityStep[] {
  if (sequence.length > 0) return sequence;
  const command = device.commands
    .map(commandOf)
    .find(({ name }) => names.includes(name.toLowerCase()));
  return command ? [{ type: 'Command', deviceId: device.id, command: command.name }] : [];
}

/** The devices of those ids that the Hub turns on and off; unknown ids are left out. */
function switchable(ids: string[], devices: readonly Device[]): Device[] {
  return ids
    .map((id) => devices.find((device) => device.id === id))
    .filter((device): device is Device => device !== undefined && !device.isPowerAlwaysOn);
}

const OFF_NAMES = [...POWER_NAMES.off, ...POWER_NAMES.toggle];
const ON_NAMES = [...POWER_NAMES.on, ...POWER_NAMES.toggle];

/**
 * What switching from `fromId` to `toId` (`"-1"` for Power off) sends, in the legacy simulator's
 * order: the stop sequence up to its `Switched` step, power off of the devices the target does
 * not use (last first), power on of those it adds (unless its start sequence turns them on), the
 * longest warm-up of those, the start sequence up to its `Switched` step, then the switch. The
 * steps after each `Switched` step run in the background, from the handover and from the switch.
 * Null when both are the same activity: nothing to do.
 */
export function simulateTransition(
  fromId: string,
  toId: string,
  activities: readonly Activity[],
  devices: readonly Device[],
): TransitionPlan | null {
  if (fromId === toId) return null;
  const from = findActivity(activities, fromId);
  const to = findActivity(activities, toId);
  const fromIds = from ? activityDeviceIds(from) : [];
  const toIds = to ? activityDeviceIds(to) : [];
  const stop = readSequence(from?.stopSequence);
  const start = readSequence(to?.startSequence);

  const timeline: SimEntry[] = [];
  const deferred: SimDeferred[] = [];
  let now = 0;
  const send = (
    step: ActivityStep,
    phase: SimPhase,
    commandMs = COMMAND_MS,
    device?: Device,
  ): void => {
    const { kind, delay } = timed(step, commandMs);
    timeline.push({
      kind,
      phase,
      ...(device && { phaseDevice: device.id }),
      deviceId: String(step.deviceId || device?.id || ''),
      command: step.command ?? '',
      start: now,
      delay,
    });
    now += delay;
  };

  const [stopHead, stopTail] = splitAtSwitched(stop);
  for (const step of stopHead) send(step, 'exit');
  if (stopTail) {
    timeline.push({ kind: 'handover', start: now });
    deferred.push(...deferredTail(stopTail, 'stop', now));
  }

  const leaving = switchable(
    fromIds.filter((id) => !toIds.includes(id)),
    devices,
  ).reverse();
  for (const device of leaving) {
    const commandMs = device.interDeviceDelay || COMMAND_MS;
    const steps = powerSteps(device, readSequence(device.powerOffSequence), OFF_NAMES);
    for (const step of steps) send(step, 'power-off', commandMs, device);
  }

  let warmup = 0;
  const entering = switchable(
    toIds.filter((id) => !fromIds.includes(id)),
    devices,
  );
  for (const device of entering) {
    if (start.some((step) => stepUsesCommand(step, device.id, ON_NAMES))) continue;
    const commandMs = device.interDeviceDelay ?? COMMAND_MS;
    const steps = powerSteps(device, readSequence(device.powerOnSequence), ON_NAMES);
    for (const step of steps) send(step, 'power-on', commandMs, device);
    warmup = Math.max(warmup, device.powerOnDelay ?? 0);
  }
  if (warmup > 0) send({ type: 'Delay', deviceId: '0', command: '', delay: warmup }, 'warmup');

  const [startHead, startTail] = splitAtSwitched(start);
  for (const step of startHead) send(step, 'enter');
  const switchedAt = now;
  timeline.push({ kind: 'switched', start: switchedAt });
  if (startTail) deferred.push(...deferredTail(startTail, 'start', switchedAt));

  const steps = timeline.filter((entry) => entry.kind === 'command' || entry.kind === 'delay');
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
