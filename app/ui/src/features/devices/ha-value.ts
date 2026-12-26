import { commandIndex, commandOf } from '../../lib/services/devices';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { haCommand, haKind } from './devices';

/**
 * The fixed value a binding or a step carries for a Home Assistant slider or select (docs/API.md
 * 12.4): a number from 0 to 1 for a slider, which the editors show as a percentage or, for a
 * thermostat's target, in its degrees, or one of a select's `options`. Pure functions; the editors
 * keep the form's text.
 */

/** What 0 and 1 of a thermostat's target stand for, and its step (docs/API.md 12.2). */
export interface HaRange {
  low: number;
  high: number;
  step: number;
  unit: string;
}

/** What value a command takes: none for a command that is not a Home Assistant slider or select. */
export type HaValueSpec =
  { kind: 'slider'; range?: HaRange } | { kind: 'select'; options: string[] };

/** The range of a slider that has one with a step and a unit, else undefined: a percentage. */
function rangeOf(command: DeviceCommand | null | undefined): HaRange | undefined {
  const { range, step, unit } = command ?? {};
  if (!Array.isArray(range) || range.length !== 2 || typeof unit !== 'string') return undefined;
  const [low, high] = range;
  if (![low, high, step].every(Number.isFinite) || low >= high || !(step! > 0)) return undefined;
  return { low, high, step: step!, unit };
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
    const range = rangeOf(haCommand(device, command, devices));
    return range ? { kind, range } : { kind };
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
