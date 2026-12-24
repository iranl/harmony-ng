import { POWER_NAMES } from '../../lib/services/devices';
import type { Activity, ActivityStep, StoredSequence } from '../../lib/services/types';

/**
 * The steps of a turn-on or turn-off sequence (docs/API.md 4.6), as the Hub reads and stores
 * them. Only this module knows the step format: the completion rules of
 * docs/ACTIVITY_FSM_DESIGN.md section 4 (lot 09) extend it here. A step keeps every field it
 * came with, those this module does not know included, so a save changes only what was edited.
 */

export type StepKind = 'command' | 'delay' | 'switched' | 'if';

/** Bounds of the Hub (config_sanitize.c): a delay up to 120 s, a hold up to 10 s. */
export const MAX_DELAY_MS = 120000;
export const MAX_HOLD_MS = 10000;
/** A Delay step without its delay waits one second (docs/API.md 4.6). */
export const DEFAULT_DELAY_MS = 1000;
/** What a held key starts with in the editor, as the legacy editor offers. */
export const DEFAULT_HOLD_MS = 2000;

const same = (a: string | undefined, b: string): boolean => a?.toLowerCase() === b.toLowerCase();

/** What a step does, by the Hub's own rules (`sanitize_activity_steps`). */
export function stepKind(step: ActivityStep): StepKind {
  if (same(step.type, 'If')) return 'if';
  if (same(step.type, 'Switched') || same(step.type, 'ActivitySwitched')) return 'switched';
  if (same(step.command, 'Switched')) return 'switched';
  if (same(step.type, 'Delay') || ((step.delay ?? 0) > 0 && !step.command)) return 'delay';
  return 'command';
}

/** A command step without its command, as "Add a command" leaves it: the Hub skips it. */
export function commandMissing(step: ActivityStep): boolean {
  return stepKind(step) === 'command' && !step.command;
}

export function commandStep(deviceId: string, command: string): ActivityStep {
  return { type: 'Command', deviceId, command };
}

export function delayStep(delay = DEFAULT_DELAY_MS): ActivityStep {
  return { type: 'Delay', deviceId: '0', command: '', delay };
}

/** The point from which the activity counts as started; the steps after it run in the background. */
export function switchedStep(): ActivityStep {
  return { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 };
}

function toInt(text: string | undefined): number {
  const value = Number.parseInt(text ?? '', 10);
  return Number.isFinite(value) ? value : 0;
}

/**
 * One text line, `Type|deviceId|command|delay|hold`, read as `build_activity_steps_cjson()`
 * (http_api_activities.c) reads it: `Delay|1500` and `Delay|0|1500` hold their delay in the
 * second or third field, `IRCommand` and any other type is a device command.
 */
function readLine(line: string): ActivityStep {
  const [type = '', deviceId = '', command = '', delayText, holdText] = line.split('|');
  let delay = toInt(delayText);
  if (same(type, 'Delay')) {
    if (delayText === undefined || delayText === '') delay = toInt(deviceId) || toInt(command);
    return delayStep(delay > 0 ? delay : DEFAULT_DELAY_MS);
  }
  if (same(type, 'Switched') || same(type, 'ActivitySwitched') || same(command, 'Switched')) {
    return switchedStep();
  }
  const step: ActivityStep = same(type, 'BTCommand')
    ? { type: 'BTCommand', deviceId: deviceId || '0', command }
    : commandStep(deviceId, command);
  if (delay > 0) step.delay = delay;
  const hold = toInt(holdText);
  if (hold > 0 && step.type === 'Command') step.hold = hold;
  return step;
}

/** A stored sequence as a list of steps: a list as it is, text one step per line. */
export function readSequence(stored: StoredSequence | null | undefined): ActivityStep[] {
  if (Array.isArray(stored)) return stored.map((step) => ({ ...step }));
  if (typeof stored !== 'string') return [];
  return stored
    .split(/[\r\n]+/)
    .filter((line) => line !== '')
    .map(readLine);
}

/**
 * The steps with those in the branches of their If steps (docs/API.md 4.6c), each If before them.
 * The app shows an If step as one line and keeps it as it came: it has no editor for it.
 */
export function allSteps(steps: readonly ActivityStep[]): ActivityStep[] {
  return steps.flatMap((step) =>
    stepKind(step) === 'if'
      ? [step, ...allSteps(step.then ?? []), ...allSteps(step.else ?? [])]
      : [step],
  );
}

/**
 * The ids of the devices an activity uses: its own, then those its sequences name (start, then
 * stop, or only those given), each once. `"0"`, the Hub itself, is not a device.
 */
export function activityDeviceIds(
  activity: Pick<Activity, 'deviceIds' | 'startSequence' | 'stopSequence'>,
  sequences: readonly ('startSequence' | 'stopSequence')[] = ['startSequence', 'stopSequence'],
): string[] {
  const ids = new Set(activity.deviceIds.map(String));
  for (const step of sequences.flatMap((key) => allSteps(readSequence(activity[key])))) {
    const id = String(step.deviceId ?? '');
    if (id !== '' && id !== '0') ids.add(id);
  }
  return [...ids];
}

/** A command step whose device has a command of that name, letter case aside as on the Hub. */
export function stepUsesCommand(step: ActivityStep, deviceId: string, names: string[]): boolean {
  return (
    stepKind(step) === 'command' &&
    step.deviceId === deviceId &&
    names.some((name) => same(step.command, name))
  );
}

const ON_NAMES = [...POWER_NAMES.on, ...POWER_NAMES.toggle];
const OFF_NAMES = [...POWER_NAMES.off, ...POWER_NAMES.toggle];

/** A power-on (`on`) or power-off step of that device, by its command's name (`cmd_is_power()`). */
export function isPowerStep(step: ActivityStep, deviceId: string, on: boolean): boolean {
  return stepUsesCommand(step, deviceId, on ? ON_NAMES : OFF_NAMES);
}

/** A raw Bluetooth code, which the Hub sends as a `BTCommand` step whatever its type says. */
export const RAW_BT = /^(HID|BT):/;

/**
 * The step with another command. The command id, transport, plugin and fixed value pointed at
 * the old command, so they go, and so does what the device state had to show after it; everything
 * else (delay, hold, fields of later formats) stays. A raw Bluetooth step given a device command
 * becomes a device command step.
 */
export function withCommand(step: ActivityStep, deviceId: string, command: string): ActivityStep {
  const type = RAW_BT.test(command)
    ? 'BTCommand'
    : same(step.type, 'BTCommand')
      ? 'Command'
      : step.type;
  const next: ActivityStep = { ...step, type, deviceId, command };
  delete next.commandId;
  delete next.transport;
  delete next.plugin;
  // The fixed value of a Home Assistant slider or select was the old command's (docs/API.md 12.4).
  if (!same(step.command, command) || step.deviceId !== deviceId) {
    delete next.value;
    // The Hub refuses a condition the new command cannot reach ("input=HDMI 1", docs/API.md 4.6).
    if (next.complete === 'verified') delete next.complete;
    delete next.verify;
  }
  // A raw Bluetooth code has no hold (docs/API.md 4.6).
  if (type === 'BTCommand') delete next.hold;
  return next;
}
