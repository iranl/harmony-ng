import type { CommandClass, Device, DeviceCommand } from '../../lib/services/types';
import { commandTransport } from './devices';
import { DOUBLE_PRESS_MS, LONG_PRESS_MS } from '../settings/remotes/remote-config';

/**
 * Pure helpers describing how physical and on-screen buttons behave when held,
 * mirroring `hw_command_is_repeatable()` in `payload/source/cmd_class.h` and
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

/** Exact fire-once command names from `cmd_class_name_is_fire_once_default()` in `payload/source/cmd_class.h`. */
export const FIRE_ONCE_NAMES: ReadonlySet<string> = new Set([
  'connect',
  'disconnect',
  'bt_connect',
  'bt_disconnect',
  'powertoggle',
  'poweron',
  'poweroff',
  'power',
  'mute',
  'mutetoggle',
  'audiomute',
  'subtitles',
  'subtitle',
  'caption',
  'closedcaption',
  'cc',
  'eject',
  'sleep',
]);

function isMqttDevice(device: Device): boolean {
  const raw = device as unknown as Record<string, unknown>;
  const enabled = raw['mqttEnabled'];
  if (enabled === true) return true;
  if (typeof enabled === 'number' && enabled > 0) return true;
  if (typeof enabled === 'string' && (enabled === '1' || enabled.toLowerCase() === 'true')) {
    return true;
  }
  if (typeof device.type === 'string' && device.type.toLowerCase().includes('mqtt')) return true;
  if (
    typeof device.manufacturer === 'string' &&
    device.manufacturer.toLowerCase().includes('mqtt')
  ) {
    return true;
  }
  const topic = raw['mqttTopic'];
  return typeof topic === 'string' && topic.length > 0;
}

/**
 * Resolves whether a command repeats while held on the Hub, mirroring
 * `hw_command_is_repeatable()` in `payload/source/cmd_class.h`.
 * Returns `null` when no device or command is provided.
 */
export function effectiveHoldBehavior(
  device: Device | null | undefined,
  command: DeviceCommand | null | undefined,
): { mode: CommandClass; repeats: boolean } | null {
  if (!device || !command) return null;

  const explicit = command.commandClass;
  if (explicit === 'repeatable') return { mode: 'repeatable', repeats: true };
  if (explicit === 'fire_once') return { mode: 'fire_once', repeats: false };

  const isMacroCmd =
    command.transport === 'macro' ||
    (Array.isArray(command.macroSteps) && command.macroSteps.length > 0);
  if (isMacroCmd) return { mode: 'auto', repeats: false };

  const combined = device.type === 'Combined';
  const transport = commandTransport(device, command);

  // Home Assistant decides repeat vs one-shot in ha_command_send(), never here.
  if (
    device.type === 'HomeAssistant' ||
    (combined && (transport === 'ha' || Boolean(command.ha)))
  ) {
    return { mode: 'auto', repeats: true };
  }

  if (combined) {
    if (transport === 'network' || transport === 'mqtt') {
      return { mode: 'auto', repeats: false };
    }
  } else {
    if (transport === 'network') return { mode: 'auto', repeats: false };
    const isPlugin =
      Boolean(device.plugin) ||
      (typeof device.type === 'string' && device.type.toLowerCase().startsWith('plugin:'));
    if (!isPlugin && isMqttDevice(device)) return { mode: 'auto', repeats: false };
  }

  const code =
    (typeof command.keyCode === 'string' && command.keyCode) ||
    (typeof command.raw === 'string' ? command.raw : '');
  if (code.startsWith('BLE_ADV:') || code.startsWith('G:MQTT')) {
    return { mode: 'auto', repeats: false };
  }

  const lower = command.name.toLowerCase();
  if (
    FIRE_ONCE_NAMES.has(lower) ||
    lower.startsWith('toggle') ||
    lower.startsWith('input') ||
    lower.startsWith('source')
  ) {
    return { mode: 'auto', repeats: false };
  }

  const isInput = device.inputs?.some((entry) => entry.command?.toLowerCase() === lower) ?? false;
  if (isInput) return { mode: 'auto', repeats: false };

  return { mode: 'auto', repeats: true };
}
