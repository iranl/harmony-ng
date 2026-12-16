import type { ClimateState } from '../../../lib/services/ir-files';

/**
 * The air conditioner picker of a SmartIR climate file (legacy `climateOptions`, `climateMatch`,
 * since #347): every state of the unit is a code, so the file is imported for the modes, fan
 * speeds, swing and temperature range picked, and the device stays small.
 */

/** A remote takes at most this many commands of a device (legacy `irdb_ac_too_many`). */
export const REMOTE_COMMANDS_MAX = 255;

/** What a climate file's states offer, in the file's order, or what is picked of it. */
export interface ClimateChoice {
  readonly modes: readonly string[];
  readonly fans: readonly string[];
  readonly swings: readonly string[];
  /** The temperature range; null when no state has a temperature. */
  readonly min: number | null;
  readonly max: number | null;
}

/** The states a file's codes set, or null for a file with none (no climate file). */
export function climateOptions(
  commands: readonly { readonly climates?: readonly ClimateState[] }[],
): ClimateChoice | null {
  const states = commands.flatMap(({ climates = [] }) => climates);
  if (states.length === 0) return null;
  const distinct = (values: string[]) => [...new Set(values.filter(Boolean))];
  const temps = states.flatMap(({ temp }) => (temp === null ? [] : [temp]));
  return {
    modes: distinct(states.map(({ mode }) => mode)),
    fans: distinct(states.map(({ fan }) => fan)),
    swings: distinct(states.map(({ swing }) => swing)),
    min: temps.length ? Math.min(...temps) : null,
    max: temps.length ? Math.max(...temps) : null,
  };
}

/**
 * The choice a file opens with: all of it, or, when it has more codes the Hub can send than a
 * remote takes, no mode at all, so the user picks first (only the codes that set no state stay).
 */
export function firstChoice(options: ClimateChoice, sendable: number): ClimateChoice {
  return sendable > REMOTE_COMMANDS_MAX ? { ...options, modes: [] } : options;
}

/**
 * Whether a code is in the choice: one of its states is (a fan speed, swing or temperature the
 * state does not have counts as any), and a code that sets no state (Off) always is.
 */
export function climateMatch(
  { climates = [] }: { readonly climates?: readonly ClimateState[] },
  choice: ClimateChoice,
): boolean {
  if (climates.length === 0) return true;
  return climates.some(
    ({ mode, fan, swing, temp }) =>
      choice.modes.includes(mode) &&
      (!fan || choice.fans.includes(fan)) &&
      (!swing || choice.swings.includes(swing)) &&
      (temp === null ||
        choice.min === null ||
        choice.max === null ||
        (temp >= choice.min && temp <= choice.max)),
  );
}

/** A state key as the picker shows it: `fan_only` gives `fan only`. */
export const climateLabel = (key: string) => key.replace(/_/g, ' ');
