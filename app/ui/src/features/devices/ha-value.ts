import { formatNumber } from '../../lib/i18n/index.svelte';
import { commandIndex, commandOf } from '../../lib/services/devices';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { haCommand, haKind } from './devices';

/**
 * The fixed value a binding or a step carries for a Home Assistant slider or select (docs/API.md
 * 12.4): a number from 0 to 1 for a slider, which the editors show as a percentage or, for a
 * thermostat's target, in its degrees, or one of a select's `options`. Pure functions; the editors
 * keep the form's text. A binding can change a slider by a step instead (`by`), which an activity
 * step cannot.
 */

/** What 0 and 1 of a thermostat's target stand for, and its step (docs/API.md 12.2). */
export interface HaRange {
  low: number;
  high: number;
  step: number;
  unit: string;
}

/** How much a key may change a slider by, in the slider's own unit (docs/API.md 12.4 `by`). */
export interface HaStep {
  unit: string;
  step: number;
  max: number;
}

/** The fixed value a binding carries, or the step it changes the slider by. */
export interface FixedValue {
  value?: number | string;
  by?: number;
}

/** What a binding has stored, as it came from the Hub. */
export interface Stored {
  value?: unknown;
  by?: unknown;
}

/** What value a command takes: none for a command that is not a Home Assistant slider or select. */
export type HaValueSpec =
  | {
      kind: 'slider';
      range?: HaRange;
      /** Present when the catalog says a key may change the slider by a step. */
      by?: HaStep;
    }
  | { kind: 'select'; options: string[] };

/** The range of a slider that has one with a step and a unit, else undefined: a percentage. */
function rangeOf(command: DeviceCommand | null | undefined): HaRange | undefined {
  const { range, step, unit } = command ?? {};
  if (!Array.isArray(range) || range.length !== 2 || typeof unit !== 'string') return undefined;
  const [low, high] = range;
  if (![low, high, step].every(Number.isFinite) || low >= high || !(step! > 0)) return undefined;
  return { low, high, step: step!, unit };
}

/** The steps of a slider the catalog marks with `by`; one with a range and no unit is in kelvin. */
function stepOf(command: DeviceCommand | null | undefined): HaStep | undefined {
  if (command?.by !== true) return undefined;
  const range = rangeOf(command);
  if (range) {
    const max = Number((range.high - range.low).toFixed(3));
    return { unit: range.unit, step: range.step, max };
  }
  const [low, high] = command.range ?? [];
  if (Number.isFinite(low) && Number.isFinite(high) && low < high) {
    return { unit: 'K', step: 1, max: high - low };
  }
  return { unit: '%', step: 1, max: 100 };
}

/**
 * The value a command takes, a Combined device's `ha` command's through the command it points at
 * (3.10); null for any other command, and for a select whose catalog gave no options.
 */
export function haValueSpec(
  device: Device | null | undefined,
  command: DeviceCommand | null | undefined,
  devices: readonly Device[],
): HaValueSpec | null {
  if (!device || !command) return null;
  const kind = haKind(device, command, devices);
  if (kind === 'slider') {
    const target = haCommand(device, command, devices);
    const range = rangeOf(target);
    const by = stepOf(target);
    return { kind, ...(range && { range }), ...(by && { by }) };
  }
  if (kind !== 'select') return null;
  const options = haCommand(device, command, devices)?.options;
  const valid = Array.isArray(options)
    ? options.filter((option): option is string => typeof option === 'string' && option !== '')
    : [];
  return valid.length ? { kind, options: valid } : null;
}

/**
 * The value a binding's command takes, the command found as the Hub finds it: by id, then by
 * name and transport, then by name (commandIndex).
 */
export function bindingValueSpec(
  device: Device | null | undefined,
  binding: { command?: string; commandId?: string; transport?: string },
  devices: readonly Device[],
): HaValueSpec | null {
  if (!device || !binding.command) return null;
  const commands = device.commands.map(commandOf);
  return haValueSpec(device, commands[commandIndex(commands, binding)], devices);
}

/** A slider's percentage, to a tenth: 0.6 is "60", 0.125 is "12.5". */
const percent = (value: number): string => String(Math.round(value * 1000) / 10);

/** The value 0 to 1 of the range's step nearest to `degrees`, as the integration rounds it. */
function onStep({ low, high, step }: HaRange, degrees: number): number {
  const steps = Math.min(
    Math.round((degrees - low) / step),
    Math.floor((high - low) / step + 1e-6),
  );
  return (steps * step) / (high - low);
}

/** The degrees a slider's value stands for, on a step: 0.4348 of 15 to 32 by 0.5 is "22.5". */
const degreesText = (range: HaRange, value: number): string => {
  const at = onStep(range, range.low + value * (range.high - range.low));
  return String(Number((range.low + at * (range.high - range.low)).toFixed(3)));
};

/**
 * The form's text for a stored value: a slider's percentage or degrees, a select's option. A value
 * of the wrong type or out of range shows as it is stored, so that the editor shows what the Hub has.
 */
export function valueText(spec: HaValueSpec | null, value: unknown): string {
  if (!spec || value === undefined || value === null) return '';
  if (spec.kind === 'slider' && typeof value === 'number' && Number.isFinite(value)) {
    if (value < 0 || value > 1) return String(value);
    return spec.range ? degreesText(spec.range, value) : percent(value);
  }
  return String(value);
}

/**
 * The value the form's text stands for: a slider's percentage from 0 to 100, or its degrees within
 * its range, as 0 to 1; a select's option. Undefined for an empty field, a number out of range or
 * text that is not a number.
 */
export function valueFromText(
  spec: HaValueSpec | null,
  text: string | number | null | undefined,
): number | string | undefined {
  // An emptied number field binds `null`.
  const typed = String(text ?? '').trim();
  if (!spec || typed === '') return undefined;
  if (spec.kind === 'select') return typed;
  const number = Number(typed);
  const { low, high } = spec.range ?? { low: 0, high: 100 };
  if (!Number.isFinite(number) || number < low || number > high) return undefined;
  if (spec.range) return Number(onStep(spec.range, number).toFixed(6));
  return Math.round(number * 10) / 1000;
}

/**
 * The value a binding is saved with: the stored one while the form still shows it, so that a
 * value the field rounds (0.333 shows as 33.3) or one the Hub would refuse is not changed by an
 * edit of something else; else the form's. `stored` is undefined when the binding names another
 * command than before: a value is its own command's.
 */
export function formValue(
  spec: HaValueSpec | null,
  stored: unknown,
  text: string | number | null | undefined,
): { value?: number | string } {
  if (!spec) return {};
  const keep =
    (typeof stored === 'number' || typeof stored === 'string') &&
    valueText(spec, stored) === String(text ?? '').trim();
  if (keep) return { value: stored };
  const value = valueFromText(spec, text);
  return value === undefined ? {} : { value };
}

/**
 * Why the form's value would not be sent, or null when it would: a slider or select needs one
 * (the Hub sends nothing for a binding without it, 12.4), a slider's is a percentage from 0 to
 * 100 or degrees within its range, and a select's must be among the options of the catalog.
 */
export function valueProblem(
  spec: HaValueSpec | null,
  text: string | number | null | undefined,
): 'missing' | 'range' | 'option' | null {
  if (!spec) return null;
  const typed = String(text ?? '').trim();
  if (typed === '') return 'missing';
  if (spec.kind === 'select') return spec.options.includes(typed) ? null : 'option';
  return valueFromText(spec, typed) === undefined ? 'range' : null;
}

/** The amount of a change in the form's text: "by -5" takes 5 off, "by +" has no amount yet. */
export interface HaChange {
  sign: '+' | '-';
  amount: string;
}

export const changeText = ({ sign, amount }: HaChange): string => `by ${sign}${amount.trim()}`;

/** The change a slider's text stands for, null for a value. */
export function changeOf(
  spec: HaValueSpec | null,
  text: string | number | null | undefined,
): HaChange | null {
  if (spec?.kind !== 'slider') return null;
  const [, sign, amount] = /^by ([+-])(.*)$/.exec(String(text ?? '')) ?? [];
  return sign === undefined ? null : { sign: sign as HaChange['sign'], amount: amount!.trim() };
}

/** The step a change stands for, a whole number of the slider's steps; undefined for none. */
function byOf(steps: HaStep, { sign, amount }: HaChange): number | undefined {
  const number = Number(amount);
  if (amount === '' || !(number > 0) || number > steps.max) return undefined;
  const whole = Math.max(Math.round(number / steps.step), 1) * steps.step;
  const by = Number(Math.min(whole, steps.max).toFixed(3));
  return sign === '-' ? -by : by;
}

/**
 * Whether a held key goes on changing the slider (docs/API.md 12.4): a thermostat's target, a
 * slider with a unit, changes once per press, however long the key is held.
 */
export function changeRepeats(spec: HaValueSpec | null): boolean {
  return spec?.kind === 'slider' && !spec.range;
}

/** What a held key does with the value in the form: a change has a rule of its own. */
export function heldWith<Info extends { repeats: boolean }>(
  info: Info | null,
  spec: HaValueSpec | null,
  text: string | number | null | undefined,
): Info | null {
  if (!info || !changeOf(spec, text)) return info;
  return { ...info, repeats: info.repeats && changeRepeats(spec) };
}

/** The form's text for what a binding stores: its step, else its value ({@link valueText}). */
export function boundText(spec: HaValueSpec | null, stored: Stored | null | undefined): string {
  const { value, by } = stored ?? {};
  return spec?.kind === 'slider' && typeof by === 'number'
    ? changeText({ sign: by < 0 ? '-' : '+', amount: String(Math.abs(by)) })
    : valueText(spec, value);
}

/**
 * A command's name with the step a key changes it by: "Brightness +5 %". The unit is left out where
 * the catalog gives none now; the name alone for a key without a step.
 */
export function nameWithStep(name: string, spec: HaValueSpec | null, by: unknown): string {
  if (typeof by !== 'number') return name;
  const unit = spec?.kind === 'slider' ? (spec.by?.unit ?? spec.range?.unit) : undefined;
  const step = formatNumber(by, { signDisplay: 'always', maximumFractionDigits: 3 });
  return `${name} ${step}${unit ? ` ${unit}` : ''}`;
}

/** What a binding is saved with, as {@link formValue}: a value or a step, never both. */
export function boundValue(
  spec: HaValueSpec | null,
  stored: Stored,
  text: string | number | null | undefined,
): FixedValue {
  const change = changeOf(spec, text);
  if (!change) return formValue(spec, stored.value, text);
  if (typeof stored.by === 'number' && boundText(spec, stored) === changeText(change)) {
    return { by: stored.by };
  }
  const steps = spec?.kind === 'slider' ? spec.by : undefined;
  const by = steps && byOf(steps, change);
  return by === undefined ? {} : { by };
}

/**
 * Why what the form shows for a binding would not be sent, as {@link valueProblem}. The step it has
 * stored is saved as it is ({@link boundValue}) and sent, also when the slider's range is smaller now.
 */
export function boundProblem(
  spec: HaValueSpec | null,
  text: string | number | null | undefined,
  stored?: Stored | null,
): 'missing' | 'range' | 'option' | 'by_range' | 'no_by' | null {
  const change = changeOf(spec, text);
  if (!change || spec?.kind !== 'slider') return valueProblem(spec, text);
  if (!spec.by) return 'no_by';
  if (change.amount === '') return 'missing';
  if (stored?.by && boundText(spec, stored) === changeText(change)) return null;
  return byOf(spec.by, change) === undefined ? 'by_range' : null;
}

/**
 * The buttons of a fixed step, by their catalog key, and the slider that does the same. Not Volume up
 * and down: those are standard commands of a media device, and its keys take them by name.
 */
const STEP_BUTTONS: Readonly<Record<string, string>> = {
  bright_up: 'brightness',
  bright_down: 'brightness',
  speed_up: 'speed',
  speed_down: 'speed',
};

/**
 * Whether a new key is better given the device's slider, changed by a step, than this button of a
 * fixed step. A key that has the button keeps it, and an activity step still takes it.
 */
export function replacedBySlider(device: Device, command: DeviceCommand): boolean {
  const slider = device.type === 'HomeAssistant' && STEP_BUTTONS[command.ha?.key ?? ''];
  return (
    Boolean(slider) &&
    device.commands
      .map(commandOf)
      .some(({ ha, by }) => by === true && ha?.key === slider && ha.exported !== false)
  );
}

/** The command a new key starts with: the first one its editor offers, -1 for a device without any. */
export function firstOffered(device: Device | null | undefined): number {
  return (device?.commands ?? [])
    .map(commandOf)
    .findIndex((command) => !replacedBySlider(device!, command));
}
