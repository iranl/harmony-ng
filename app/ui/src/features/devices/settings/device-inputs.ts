import { t } from '../../../lib/i18n/index.svelte';
import { commandOf } from '../../../lib/services/devices';
import type { Device, DeviceInput } from '../../../lib/services/types';
import { isRecord } from '../../../lib/util/guards';

/**
 * A device's inputs as its settings page edits them (docs/API.md 3.2, legacy `device_inputs.js`):
 * rows of a name and the command that selects it, checked as the Hub checks them before a save,
 * which the Hub checks again and refuses with `400` naming the entry.
 */
export const INPUTS_MAX = 32;
export const INPUT_NAME_MAX_BYTES = 63;

/** An input as typed: '' for no name, and for no command. */
export type InputRow = Required<DeviceInput>;

/** The device's list as the Hub sends it; [] when it has none. */
export function readInputs(device: Device): InputRow[] {
  return (Array.isArray(device.inputs) ? device.inputs : []).filter(isRecord).map((entry) => ({
    name: typeof entry.name === 'string' ? entry.name : '',
    command: typeof entry.command === 'string' ? entry.command : '',
  }));
}

/** What a save sends: names trimmed, rows with neither a name nor a command left out. */
export function filledInputs(rows: readonly InputRow[]): InputRow[] {
  return rows
    .map(({ name, command }) => ({ name: name.trim(), command }))
    .filter(({ name, command }) => name !== '' || command !== '');
}

/** Whether the device reaches an input without a command: through its menu (docs/API.md 4.6a). */
export const hasInputMenu = (device: Device): boolean => isRecord(device.inputSwitching);

/** The commands an input can name: the device's own, each name once. */
export function inputCommands(device: Device): string[] {
  return [...new Set(device.commands.map((command) => commandOf(command).name))];
}

/** Names as the Hub compares them: A to Z without case, other letters as they are. */
const fold = (name: string) => name.replace(/[A-Z]/g, (letter) => letter.toLowerCase());
const bytes = (text: string) => new TextEncoder().encode(text).length;
// eslint-disable-next-line no-control-regex -- the Hub refuses these in a name
const CONTROL = /[\u0000-\u001f\u007f-\u009f]/;

/** What is wrong with a row, by field, in words. */
export interface InputRowProblems {
  name?: string;
  command?: string;
}

export interface InputProblems {
  /** A problem of the whole list. */
  list?: string;
  /** By the row's place among the rows as typed. */
  rows: Record<number, InputRowProblems>;
}

/**
 * The Hub's rules (docs/API.md 3.2), row by row: a name of 1 to 63 bytes without control
 * characters, used once (A to Z without case), and a command of the device, which only a device
 * with an input menu (`menu`) can do without. An empty row is left out of the save, and so out of
 * the checks.
 */
export function inputProblems(
  rows: readonly InputRow[],
  commands: readonly string[],
  menu = false,
): InputProblems {
  const problems: InputProblems = { rows: {} };
  const filled = rows.filter(({ name, command }) => name.trim() !== '' || command !== '');
  if (filled.length > INPUTS_MAX) problems.list = t('device_inputs.too_many', { max: INPUTS_MAX });
  const seen = new Set<string>();
  const known = new Set(commands.map(fold));
  rows.forEach(({ name: typed, command }, index) => {
    const name = typed.trim();
    if (name === '' && command === '') return;
    const row: InputRowProblems = {};
    if (name === '') row.name = t('device_inputs.name_required');
    else if (bytes(name) > INPUT_NAME_MAX_BYTES)
      row.name = t('device_inputs.name_long', { max: INPUT_NAME_MAX_BYTES });
    else if (CONTROL.test(name)) row.name = t('device_inputs.name_control');
    else if (seen.has(fold(name))) row.name = t('device_inputs.name_taken');
    seen.add(fold(name));
    if (command === '') {
      if (!menu) row.command = t('device_inputs.command_required');
    } else if (!known.has(fold(command))) row.command = t('device_inputs.command_missing');
    if (row.name || row.command) problems.rows[index] = row;
  });
  return problems;
}

/** Whether any rule is broken. */
export function hasInputProblems(problems: InputProblems): boolean {
  return problems.list !== undefined || Object.keys(problems.rows).length > 0;
}

/**
 * Where the Hub's refusal of a list goes (docs/API.md 3.2): `inputs[2] "…": …` names the entry
 * the save sent, found among the rows as typed (`row`); `inputs: …` is about the whole list.
 * Null for another error.
 */
export function hubInputError(
  message: string,
  rows: readonly InputRow[],
): { row?: number; text: string } | null {
  const entry = /^inputs\[(\d+)\]/.exec(message);
  if (entry) {
    const sent = Number(entry[1]);
    const row = rows
      .map(({ name, command }, index) => ({ filled: name.trim() !== '' || command !== '', index }))
      .filter(({ filled }) => filled)[sent]?.index;
    return row === undefined ? { text: message } : { row, text: message };
  }
  return message.startsWith('inputs:') ? { text: message } : null;
}
