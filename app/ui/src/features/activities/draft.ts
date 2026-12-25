import { POWER_OFF_ID, type ActivitySaveRequest } from '../../lib/services/activities';
import { commandOf, POWER_NAMES, type PowerAction } from '../../lib/services/devices';
import type { Activity, ActivityStep, Device } from '../../lib/services/types';
import {
  activityDeviceIds,
  allSteps,
  commandMissing,
  commandStep,
  isPowerStep,
  RAW_BT,
  readSequence,
  stepKind,
  stepUsesCommand,
  withCommand,
} from './sequence';
import {
  branchesEmpty,
  conditionLeaves,
  leafDevice,
  neverKnown,
  stateRefused,
  unknownChosen,
} from './conditions';
import { hasLostState, hasLostWait, stepPowers, withoutLostWait } from './step-rules';

/**
 * An activity being edited: what the editor changes, and the stored activity's other fields,
 * sent back as they were so a save loses nothing (its `type`, `isDefault`, later fields).
 */
export interface ActivityDraft {
  /** Absent for an activity the Hub does not have yet. */
  readonly id?: string;
  name: string;
  icon: string;
  /** Display Order, 0 to 99 (docs/API.md 4.1). */
  order: number;
  /** The participating devices in power-on order: the Hub powers them on in this order. */
  deviceIds: string[];
  startSequence: ActivityStep[];
  stopSequence: ActivityStep[];
  readonly rest: Readonly<Record<string, unknown>>;
}

export const MAX_ORDER = 99;
/** The icon a new activity starts with, as in the legacy editor. */
export const DEFAULT_ICON = 'watchtv.png';

export function draftFromActivity(activity: Activity): ActivityDraft {
  const { id, name, icon, order, deviceIds, startSequence, stopSequence, ...rest } = activity;
  return {
    id,
    name,
    icon: icon ?? DEFAULT_ICON,
    order,
    // A device listed twice (a hand-edited file) is powered on once, at its first place.
    deviceIds: [...new Set(deviceIds ?? [])],
    startSequence: readSequence(startSequence),
    stopSequence: readSequence(stopSequence),
    rest,
  };
}

/** The order after the highest one, as the Hub gives a new activity (docs/API.md 4.6). */
export function nextOrder(activities: readonly Activity[]): number {
  const orders = activities.map((activity) => activity.order).filter(Number.isFinite);
  return orders.length === 0 ? 0 : Math.min(MAX_ORDER, Math.max(...orders) + 1);
}

export function newDraft(activities: readonly Activity[]): ActivityDraft {
  return {
    name: '',
    icon: DEFAULT_ICON,
    order: nextOrder(activities),
    deviceIds: [],
    startSequence: [],
    stopSequence: [],
    rest: { type: 'Custom' },
  };
}

/** A new activity with the devices and steps of `activity`, listed last. */
export function duplicateDraft(
  activity: Activity,
  activities: readonly Activity[],
  name: string,
): ActivityDraft {
  return { ...draftFromActivity(activity), id: undefined, name, order: nextOrder(activities) };
}

export function saveRequest(draft: ActivityDraft): ActivitySaveRequest {
  return {
    ...draft.rest,
    ...(draft.id === undefined ? {} : { id: draft.id }),
    name: draft.name.trim(),
    icon: draft.icon,
    order: draft.order,
    deviceIds: draft.deviceIds,
    startSequence: draft.startSequence,
    stopSequence: draft.stopSequence,
  };
}

/** Whether the draft would save something other than `saved`. */
export function draftChanged(draft: ActivityDraft, saved: ActivityDraft): boolean {
  return JSON.stringify(saveRequest(draft)) !== JSON.stringify(saveRequest(saved));
}

type DeviceCommand = Device['commands'][number];

/**
 * Whether a device command selects an input: its explicit class, else the stock `Input<Name>`
 * naming (docs/ACTIVITY_FSM_DESIGN.md section 6).
 */
export function isInputCommand(command: DeviceCommand): boolean {
  if (typeof command !== 'string' && command.class !== undefined) return command.class === 'input';
  return /^input./i.test(commandOf(command).name);
}

export function inputCommands(device: Device): string[] {
  return device.commands.filter(isInputCommand).map((command) => commandOf(command).name);
}

/** Of the activity's devices that have inputs, how many switch to one, under a condition or not. */
export function inputCount(
  draft: ActivityDraft,
  devices: readonly Device[],
): { set: number; total: number } {
  const withInputs = draftDevices(draft, devices).filter(
    (device) => inputCommands(device).length > 0,
  );
  const set = withInputs.filter((device) => sendsInput(draft.startSequence, device)).length;
  return { set, total: withInputs.length };
}

/** The index of the device's input step in the turn-on sequence, -1 when it has none. */
function inputStepIndex(steps: readonly ActivityStep[], device: Device): number {
  const inputs = inputCommands(device);
  return steps.findIndex((step) => stepUsesCommand(step, device.id, inputs));
}

/** Whether a step switches the device to an input, those in the branches of an If step included. */
function sendsInput(steps: readonly ActivityStep[], device: Device): boolean {
  return inputStepIndex(allSteps(steps), device) >= 0;
}

/** Whether only a step under a condition switches the device to an input. */
export function inputInCondition(draft: ActivityDraft, device: Device): boolean {
  return deviceInput(draft, device) === null && sendsInput(draft.startSequence, device);
}

/** The input the activity switches the device to whatever a condition says, `null` when none. */
export function deviceInput(draft: ActivityDraft, device: Device): string | null {
  const index = inputStepIndex(draft.startSequence, device);
  return index < 0 ? null : (draft.startSequence[index].command ?? null);
}

/**
 * The turn-on sequence with the device switched to `input`, or to none. An input already in the
 * sequence is changed in place, keeping its delay and hold; a new one goes before the Switched
 * step, so the activity counts as started once its inputs are set.
 */
export function withDeviceInput(
  steps: readonly ActivityStep[],
  device: Device,
  input: string | null,
): ActivityStep[] {
  const next = [...steps];
  const index = inputStepIndex(next, device);
  if (index >= 0) {
    if (input === null) next.splice(index, 1);
    else next[index] = withoutLostWait(withCommand(next[index], device.id, input), device);
    return next;
  }
  if (input === null) return next;
  const switched = next.findIndex((step) => stepKind(step) === 'switched');
  next.splice(switched < 0 ? next.length : switched, 0, commandStep(device.id, input));
  return next;
}

/** Letters and digits only, lower case: `InputBlu-ray` and `Blu Ray` both give `bluray`. */
const word = (text: string): string => text.toLowerCase().replace(/[^a-z0-9]/g, '');

/** A TV: it shows the others' picture, so it is the last pick for a source's role. */
export const isDisplay = (device: Device): boolean =>
  /television|^tv$/.test(word(device.type ?? ''));

/** What a source device can be called in an input's name: its name, words, model and type. */
function sourceWords(device: Device): string[] {
  const words = [device.name, device.model, device.manufacturer, device.type]
    .flatMap((text) => [text ?? '', ...(text ?? '').split(/[\s_/-]+/)])
    .map(word)
    .filter((text) => text.length >= 2);
  // The stock type names of a few sources, as their inputs are named on receivers and TVs.
  const type = word(device.type ?? '');
  if (type === 'bt' || type === 'bluetooth') words.push('bluetooth');
  if (isDisplay(device)) words.push('tv', 'tvaudio');
  if (type.includes('game')) words.push('game');
  return words;
}

/**
 * The input proposed for `device`: its only input, or the one named after another device of the
 * activity (a receiver's `InputGame` for a game console). A TV is tried last: it shows the
 * picture of the others, so a receiver's TV input is only the answer when no source fits.
 * `null` when nothing fits.
 */
export function proposedInput(device: Device, others: readonly Device[]): string | null {
  const inputs = inputCommands(device);
  if (inputs.length === 1) return inputs[0];
  const sources = [...others].sort((a, b) => Number(isDisplay(a)) - Number(isDisplay(b)));
  for (const other of sources) {
    const words = sourceWords(other);
    const match = inputs.find((input) => words.includes(word(input.slice('input'.length))));
    if (match) return match;
  }
  return null;
}

/**
 * How the Hub powers the device when an activity starts or stops (orchestrator_queue.c): not at
 * all, by its own power sequence, by PowerOn and PowerOff, by a power toggle, or it cannot.
 */
export type PowerRole = 'always_on' | 'sequence' | 'discrete' | 'toggle' | 'none';

export function powerRole(device: Device): PowerRole {
  if (device.isPowerAlwaysOn) return 'always_on';
  if ((device.powerOnSequence?.length ?? 0) > 0) return 'sequence';
  const names = device.commands.map((command) => commandOf(command).name.toLowerCase());
  const has = (action: PowerAction) => POWER_NAMES[action].some((name) => names.includes(name));
  if (has('on')) return 'discrete';
  if (has('toggle')) return 'toggle';
  return 'none';
}

/**
 * A power-on (`on`) or power-off step of `device`, as `cmd_is_power()` tells (orchestrator_queue.c):
 * a Home Assistant device's by the command's class, which follows the name only when it has none
 * (docs/API.md 12.2); any other device's by name.
 */
function switchesPower(step: ActivityStep, device: Device, on: boolean): boolean {
  if (device.type === 'HomeAssistant') {
    const command = device.commands
      .map(commandOf)
      .find(({ name }) => stepUsesCommand(step, device.id, [name]));
    if (!command) return false;
    if (command.class !== undefined) {
      return [on ? 'power_on' : 'power_off', 'power_toggle'].includes(command.class);
    }
  }
  return isPowerStep(step, device.id, on);
}

/**
 * The devices whose own power-on (`start`) or power-off (`stop`) the Hub leaves out because a step
 * of that sequence switches them (`in_start_seq`, `in_stop_seq` in `orch_build_steps()`); the
 * warm-up time goes with the power-on. The Hub counts the devices the turn-on steps name as the
 * activity's own, and Power Off has none.
 */
export function replacedPower(
  draft: ActivityDraft,
  sequence: 'start' | 'stop',
  devices: readonly Device[],
): Device[] {
  if (draft.id === POWER_OFF_ID) return [];
  const on = sequence === 'start';
  const steps = on ? draft.startSequence : draft.stopSequence;
  const ids = activityDeviceIds(draft, ['startSequence']);
  return devices.filter(
    (device) =>
      ids.includes(device.id) &&
      !device.isPowerAlwaysOn &&
      steps.some((step) => switchesPower(step, device, on)),
  );
}

/** The devices of the draft, in power-on order; ids the Hub no longer has are left out. */
export function draftDevices(draft: ActivityDraft, devices: readonly Device[]): Device[] {
  return draft.deviceIds.flatMap((id) => devices.filter((device) => device.id === id));
}

/** The inputs filled in for the user: the input of each device, by the device's id. */
export type ProposedInputs = ReadonlyMap<string, string>;

/**
 * Fills in the input of every device of the draft that has none and can be guessed. Returns the
 * new turn-on sequence and the inputs it set, which `withoutProposed()` takes back.
 */
export function proposeInputs(
  draft: ActivityDraft,
  devices: readonly Device[],
): { startSequence: ActivityStep[]; proposed: ProposedInputs } {
  const chosen = draftDevices(draft, devices);
  let startSequence = draft.startSequence;
  const proposed = new Map<string, string>();
  for (const device of chosen) {
    // One under a condition is the user's answer too: a second one would defeat the condition.
    if (sendsInput(startSequence, device)) continue;
    const input = proposedInput(
      device,
      chosen.filter((other) => other !== device),
    );
    if (input === null) continue;
    startSequence = withDeviceInput(startSequence, device, input);
    proposed.set(device.id, input);
  }
  return { startSequence, proposed };
}

/**
 * The turn-on sequence without the proposed inputs. Every other step stays, and so does an input
 * the user changed since.
 */
export function withoutProposed(
  draft: ActivityDraft,
  proposed: ProposedInputs,
  devices: readonly Device[],
): ActivityStep[] {
  return devices
    .filter((device) => proposed.has(device.id))
    .filter((device) => deviceInput(draft, device) === proposed.get(device.id))
    .reduce((steps, device) => withDeviceInput(steps, device, null), draft.startSequence);
}

export type ProblemCode =
  | 'name_missing'
  | 'device_missing'
  | 'step_device_missing'
  | 'step_command_missing'
  | 'step_command_unknown'
  | 'step_device_outside'
  | 'step_unconfirmed'
  | 'step_unverified'
  | 'condition_device_missing'
  | 'condition_state_missing'
  | 'condition_never_known'
  | 'condition_unknown_missing'
  | 'condition_empty'
  | 'condition_power'
  | 'input_twice'
  | 'switched_twice';

/** A problem found before a save: an error stops it, a warning is shown with it. */
export interface DraftProblem {
  readonly level: 'error' | 'warning';
  readonly code: ProblemCode;
  readonly sequence?: 'start' | 'stop';
  /** 1-based position of the step. */
  readonly step?: number;
  readonly device?: string;
  readonly command?: string;
}

/**
 * The checks of one command step, its device and its command; the device when the Hub has it. A
 * step in a branch of an If step is reported at that step (`at`).
 */
function checkCommand(
  draft: ActivityDraft,
  step: ActivityStep,
  devices: readonly Device[] | null,
  rules: boolean,
  at: Pick<DraftProblem, 'sequence' | 'step'>,
  problems: DraftProblem[],
): Device | undefined {
  const command = step.command ?? '';
  if (stepKind(step) !== 'command' || RAW_BT.test(command) || devices === null) return undefined;
  const device = devices.find((candidate) => candidate.id === step.deviceId);
  if (!device) {
    problems.push({ level: 'error', code: 'step_device_missing', command, ...at });
    return undefined;
  }
  const known = device.commands.map((command) => commandOf(command).name);
  if (!known.some((name) => name.toLowerCase() === command.toLowerCase())) {
    problems.push({
      level: 'warning',
      code: 'step_command_unknown',
      device: device.name,
      command,
      ...at,
    });
  } else if (rules && hasLostWait(step, device)) {
    problems.push({ level: 'warning', code: 'step_unconfirmed', command, ...at });
  } else if (rules && hasLostState(step, device)) {
    problems.push({ level: 'warning', code: 'step_unverified', device: device.name, ...at });
  }
  // Power Off has no devices of its own: its steps may name any device.
  if (draft.id !== POWER_OFF_ID && !draft.deviceIds.includes(device.id)) {
    problems.push({ level: 'warning', code: 'step_device_outside', device: device.name, ...at });
  }
  return device;
}

/**
 * The checks of an If step and of every step in its branches, all reported at it, each problem
 * once. What stops the save is what the Hub refuses (docs/API.md 4.6c).
 */
function checkCondition(
  draft: ActivityDraft,
  step: ActivityStep,
  devices: readonly Device[] | null,
  rules: boolean,
  at: Pick<DraftProblem, 'sequence' | 'step'>,
): DraftProblem[] {
  const problems: DraftProblem[] = [];
  const add = (
    level: DraftProblem['level'],
    code: ProblemCode,
    named: Pick<DraftProblem, 'device' | 'command'> = {},
  ) => problems.push({ level, code, ...named, ...at });
  const checkIf = (condition: ActivityStep) => {
    for (const leaf of conditionLeaves(condition.when)) {
      if (devices === null) break;
      const device = devices.find(({ id }) => id === leafDevice(leaf));
      if (!device) add('error', 'condition_device_missing');
      else if (stateRefused(leaf, device)) {
        add('error', 'condition_state_missing', { device: device.name });
      } else if (neverKnown(leaf, device)) {
        add('warning', 'condition_never_known', { device: device.name });
      }
    }
    if (!unknownChosen(condition)) add('error', 'condition_unknown_missing');
    if (branchesEmpty(condition)) add('error', 'condition_empty');
  };
  for (const inner of allSteps([step])) {
    if (stepKind(inner) === 'if') checkIf(inner);
    else if (commandMissing(inner)) add('error', 'step_command_missing');
    else {
      const device = checkCommand(draft, inner, devices, rules, at, problems);
      if (device && stepPowers(inner, device)) {
        add('error', 'condition_power', { device: device.name, command: inner.command });
      }
    }
  }
  const texts = problems.map((problem) => JSON.stringify(problem));
  return problems.filter((_, index) => texts.indexOf(texts[index]!) === index);
}

function checkSequence(
  draft: ActivityDraft,
  sequence: 'start' | 'stop',
  devices: readonly Device[] | null,
  rules: boolean,
): DraftProblem[] {
  const steps = sequence === 'start' ? draft.startSequence : draft.stopSequence;
  const problems: DraftProblem[] = [];
  const inputsOf = new Map<string, string>();
  let switched = 0;
  steps.forEach((step, index) => {
    const at = { sequence, step: index + 1 };
    const kind = stepKind(step);
    if (kind === 'switched' && ++switched === 2) {
      problems.push({ level: 'warning', code: 'switched_twice', ...at });
    }
    if (commandMissing(step)) {
      problems.push({ level: 'error', code: 'step_command_missing', ...at });
      return;
    }
    if (kind === 'if') {
      problems.push(...checkCondition(draft, step, devices, rules, at));
      return;
    }
    const command = step.command ?? '';
    const device = checkCommand(draft, step, devices, rules, at, problems);
    if (!device) return;
    const isInput = inputCommands(device).some(
      (name) => name.toLowerCase() === command.toLowerCase(),
    );
    if (sequence === 'start' && isInput) {
      const earlier = inputsOf.get(device.id);
      if (earlier !== undefined && earlier.toLowerCase() !== command.toLowerCase()) {
        problems.push({
          level: 'warning',
          code: 'input_twice',
          device: device.name,
          command,
          ...at,
        });
      }
      inputsOf.set(device.id, command);
    }
  });
  return problems;
}

/**
 * The checks made before a save: a name, devices the Hub still has, steps that name a device
 * and a command it has, one input per device. Errors first. Without the Hub's devices (`null`,
 * not read yet or not readable) the checks that need them are left out rather than failed. `rules`:
 * the Hub runs the rules of a step (`hasStepRules`), which are then checked too.
 */
export function checkDraft(
  draft: ActivityDraft,
  devices: readonly Device[] | null,
  rules = false,
): DraftProblem[] {
  const problems: DraftProblem[] = [];
  if (draft.name.trim() === '') problems.push({ level: 'error', code: 'name_missing' });
  for (const id of draft.deviceIds) {
    if (devices !== null && !devices.some((device) => device.id === id)) {
      problems.push({ level: 'warning', code: 'device_missing', device: id });
    }
  }
  problems.push(
    ...checkSequence(draft, 'start', devices, rules),
    ...checkSequence(draft, 'stop', devices, rules),
  );
  return problems.sort((a, b) => (a.level === b.level ? 0 : a.level === 'error' ? -1 : 1));
}

/**
 * Whether the draft has a warning the stored activity did not have. A step that only moved keeps
 * its warnings: they are compared without its position.
 */
export function hasNewWarning(
  draft: ActivityDraft,
  saved: ActivityDraft,
  devices: readonly Device[] | null,
  rules = false,
): boolean {
  const warnings = (of: ActivityDraft) =>
    checkDraft(of, devices, rules)
      .filter(({ level }) => level === 'warning')
      .map((warning) => JSON.stringify({ ...warning, step: undefined }));
  const known = warnings(saved);
  return warnings(draft).some((warning) => !known.includes(warning));
}
