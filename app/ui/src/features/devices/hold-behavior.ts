import type { CommandClass, Device, DeviceCommand } from '../../lib/services/types';
import { commandTransport } from './devices';
import { DOUBLE_PRESS_MS, LONG_PRESS_MS } from '../settings/remotes/remote-config';

/**
 * Pure helpers describing how physical and on-screen buttons behave when held,
 * mirroring `hw_command_is_repeatable()` in `payload/source/hw_action.c` and
 * the disambiguator bounds in `docs/INPUT_MODEL.md`.
 */

export type HoldPresetId = 'fast' | 'standard' | 'deliberate' | 'custom';

export interface HoldTimingPreset {
  id: Exclude<HoldPresetId, 'custom'>;
  longPressMs: number;
  doublePressMs: number;
}

export const HOLD_TIMING_PRESETS: readonly HoldTimingPreset[] = [
  { id: 'fast', longPressMs: 350, doublePressMs: 200 },
  { id: 'standard', longPressMs: 500, doublePressMs: 280 },
  { id: 'deliberate', longPressMs: 800, doublePressMs: 400 },
] as const;

export function matchingTimingPreset(longPressMs: number, doublePressMs: number): HoldPresetId {
  const match = HOLD_TIMING_PRESETS.find(
    (p) => p.longPressMs === longPressMs && p.doublePressMs === doublePressMs,
  );
  return match ? match.id : 'custom';
}

export function clampTiming(
  value: number,
  bounds: { readonly min: number; readonly max: number },
  fallback: number,
): number {
  if (!Number.isFinite(value)) return fallback;
  return Math.min(bounds.max, Math.max(bounds.min, Math.round(value)));
}

export function clampLongPressMs(value: number): number {
  return clampTiming(value, LONG_PRESS_MS, 500);
}

export function clampDoublePressMs(value: number): number {
  return clampTiming(value, DOUBLE_PRESS_MS, 280);
}

const FIRE_ONCE_NAMES = new Set([
  'power',
  'powertoggle',
  'poweron',
  'poweroff',
  'mute',
  'mutetoggle',
  'volumemute',
  'connect',
  'disconnect',
  'bt_connect',
  'bt_disconnect',
]);

/**
 * Resolves whether a command actually repeats while held on the Hub, taking
 * explicit `commandClass` overrides and `auto` heuristics into account.
 */
export function effectiveHoldBehavior(
  device: Device | null | undefined,
  command: DeviceCommand | null | undefined,
): { mode: CommandClass; repeats: boolean } {
  const explicit = command?.commandClass;
  if (explicit === 'repeatable') return { mode: 'repeatable', repeats: true };
  if (explicit === 'fire_once') return { mode: 'fire_once', repeats: false };
  if (!device || !command) return { mode: 'auto', repeats: true };

  const transport = commandTransport(device, command);
  const isMacroCmd =
    command.transport === 'macro' ||
    (Array.isArray(command.macroSteps) && command.macroSteps.length > 0);
  if (isMacroCmd || transport === 'network' || transport === 'mqtt') {
    return { mode: 'auto', repeats: false };
  }
  const raw = typeof command.raw === 'string' ? command.raw : '';
  const keyCode = typeof command.keyCode === 'string' ? command.keyCode : '';
  if (raw.startsWith('BLE_ADV:') || keyCode.startsWith('BLE_ADV:')) {
    return { mode: 'auto', repeats: false };
  }
  const lower = command.name.toLowerCase();
  if (
    FIRE_ONCE_NAMES.has(lower) ||
    lower.startsWith('input') ||
    lower.startsWith('source') ||
    lower.startsWith('toggle')
  ) {
    return { mode: 'auto', repeats: false };
  }
  const isInput = device.inputs?.some((entry) => entry.command.toLowerCase() === lower) ?? false;
  if (isInput) return { mode: 'auto', repeats: false };

  return { mode: 'auto', repeats: true };
}
