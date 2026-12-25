import { t } from '../../lib/i18n/index.svelte';
import type { HubStore } from '../../lib/services/hub.svelte';
import { deviceTransports } from '../../lib/services/devices';
import type { ActivityStep, Device, StepCondition } from '../../lib/services/types';
import { isRecord } from '../../lib/util/guards';
import { stateSource } from '../devices/devices';
import { readInputs } from '../devices/settings/device-inputs';
import { deviceHost } from '../remote/bt-keys';
import { conditionLabel, INPUT } from './step-rules';

/**
 * The condition of an `If` step (docs/API.md 4.6c, capability `step_conditions`) as the editor
 * shows it: one state of a device, or several of which all or any must be true, each of them
 * possibly negated. Groups within groups have no fields: they are shown as text and kept.
 */

/** Whether the Hub runs `If` steps; an older one drops them on a save. */
export function hasStepConditions(hub: Partial<Pick<HubStore, 'snapshot'>>): boolean {
  return hub.snapshot?.hub.capabilities.includes('step_conditions') ?? false;
}

/** Bounds of the Hub (step_condition.h). */
export const MAX_CONDITIONS = 8;
export const MAX_WAIT_MS = 30000;

export interface ConditionRow {
  /** The state must not be so. */
  negated: boolean;
  /** One state of one device, with the fields it came with. */
  leaf: StepCondition;
}

export interface ConditionForm {
  mode: 'all' | 'any';
  rows: ConditionRow[];
}

const GROUPS = ['all', 'any', 'not'];
const isLeaf = (value: unknown): value is StepCondition =>
  isRecord(value) && !GROUPS.some((key) => key in value);

function readRow(value: unknown): ConditionRow | null {
  if (isLeaf(value)) return { negated: false, leaf: value };
  return isRecord(value) && isLeaf(value.not) ? { negated: true, leaf: value.not } : null;
}

/** The condition as rows; null when it has groups that rows cannot show. */
export function readCondition(when: unknown): ConditionForm | null {
  const single = readRow(when);
  if (single) return { mode: 'all', rows: [single] };
  if (!isRecord(when)) return null;
  const mode = Array.isArray(when.any) ? 'any' : 'all';
  const parts = when[mode];
  if (!Array.isArray(parts) || parts.length === 0) return null;
  const rows = parts.map(readRow);
  return rows.every((row) => row !== null) ? { mode, rows } : null;
}

export function writeCondition({ mode, rows }: ConditionForm): StepCondition {
  const parts = rows.map(({ negated, leaf }) => (negated ? { not: leaf } : leaf));
  return parts.length === 1 ? parts[0]! : { [mode]: parts };
}

/** Every state a condition names, those in its groups included. */
export function conditionLeaves(when: unknown): StepCondition[] {
  if (isLeaf(when)) return [when];
  if (!isRecord(when)) return [];
  return GROUPS.flatMap((key) => {
    const parts = when[key];
    return (Array.isArray(parts) ? parts : [parts]).flatMap(conditionLeaves);
  });
}

/** The device a condition names; an old client stored its id as a number. */
export const leafDevice = (leaf: StepCondition): string => String(leaf.deviceId ?? '');

/** The state as one value for a select, written as that of a `verified` step (`input=HDMI 1`). */
export function leafState({ is, value }: StepCondition): string {
  return is === 'input' ? INPUT + (value ?? '') : (is ?? '');
}

/** The condition with another state; what the Hub does not take with that state goes. */
export function withState(leaf: StepCondition, state: string): StepCondition {
  const next: StepCondition = { ...leaf, is: state };
  delete next.value;
  if (state.startsWith(INPUT)) {
    next.is = 'input';
    next.value = state.slice(INPUT.length);
  }
  if (state === 'available' || state === 'link_up') delete next.assumed;
  // It is true or false at once, never unknown.
  if (state === 'available') delete next.wait_ms;
  return next;
}

/** The condition on another device: the state goes back to one that every device can have. */
export function withDevice(leaf: StepCondition, deviceId: string): StepCondition {
  const next: StepCondition = withState({ ...leaf, deviceId }, 'on');
  delete next.assumed;
  return next;
}

/** `start`: the state when the switch began. The Hub takes no wait for it. */
export function withMoment(leaf: StepCondition, start: boolean): StepCondition {
  const next = { ...leaf };
  delete next.at;
  if (start) {
    delete next.wait_ms;
    next.at = 'start';
  }
  return next;
}

export function withWait(leaf: StepCondition, waitMs: number): StepCondition {
  const next = { ...leaf };
  delete next.wait_ms;
  if (waitMs > 0) next.wait_ms = waitMs;
  return next;
}

/** The states a condition on the device can name; an input needs a source that reports it. */
export function deviceStates(device: Device): string[] {
  const source = stateSource(device);
  const inputs = source === 'ha' || source === 'plugin' ? readInputs(device) : [];
  return [
    'on',
    'off',
    ...inputs.filter(({ name }) => name !== '').map(({ name }) => INPUT + name),
    ...(source === 'assumed' ? [] : ['available']),
    ...(deviceHost(device) ? ['link_up'] : []),
  ];
}

/**
 * Whether the Hub refuses the state: an input the device has not, or a link it cannot have. A
 * Bluetooth device without an address of its own uses the Hub's default host, if there is one.
 */
export function stateRefused(leaf: StepCondition, device: Device): boolean {
  if (leaf.is === 'input') return !readInputs(device).some(({ name }) => name === leaf.value);
  return (
    leaf.is === 'link_up' && !deviceHost(device) && !deviceTransports(device).includes('bluetooth')
  );
}

/** Whether the Hub never knows the state (an input: never while the device is on). */
export function neverKnown(leaf: StepCondition, device: Device): boolean {
  if (leaf.assumed === true || leaf.is === 'link_up') return false;
  if (stateSource(device) === 'assumed') return true;
  return leaf.is === 'input' && !deviceStates(device).includes(leafState(leaf));
}

/** A new `If` step. Which branch runs when the state is not known is the user's to choose. */
export function conditionStep(devices: readonly Device[]): ActivityStep {
  return { type: 'If', when: newLeaf(devices), then: [], else: [] };
}

/** "Was it on already?", of a device whose state the Hub knows when there is one. */
export function newLeaf(devices: readonly Device[]): StepCondition {
  const device = devices.find((each) => stateSource(each) !== 'assumed') ?? devices[0];
  return { deviceId: device?.id ?? '', is: 'on', at: 'start' };
}

export const unknownChosen = (step: ActivityStep): boolean =>
  step.on_unknown === 'then' || step.on_unknown === 'else';

/** Neither branch has a step, which the Hub refuses. */
export const branchesEmpty = (step: ActivityStep): boolean =>
  (step.then ?? []).length === 0 && (step.else ?? []).length === 0;

/** "all of (TV: On, not (Receiver: Input CD))", for a condition the rows cannot show. */
export function conditionText(when: unknown, devices: readonly Device[]): string {
  if (isLeaf(when)) {
    const id = leafDevice(when);
    const device = devices.find((each) => each.id === id);
    return t('activity_editor.condition_text', {
      device: device?.name ?? t('activity_editor.deleted_device'),
      state: conditionLabel(leafState(when)),
    });
  }
  if (!isRecord(when)) return '';
  if ('not' in when) {
    return t('activity_editor.condition_text_not', { part: conditionText(when.not, devices) });
  }
  const parts = Array.isArray(when.any) ? when.any : Array.isArray(when.all) ? when.all : [];
  return t(when.any ? 'activity_editor.condition_text_any' : 'activity_editor.condition_text_all', {
    parts: parts.map((part) => conditionText(part, devices)).join(', '),
  });
}
