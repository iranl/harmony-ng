import type { MessageKey } from '../../../lib/i18n/index.svelte';
import { deviceNameTooLong, mqttButtonTopic, type NewDevice } from '../../../lib/services/devices';
import { pluginCombinedCommands, pluginDefaultCommands } from '../../../lib/services/plugins';
import type { DeviceCommand, InstalledPlugin } from '../../../lib/services/types';
import type { CombinedTransport } from '../devices';
import { configValues, defaultConfig, type ConfigValue } from '../plugin-config';
import { IR_PORTS_ALL } from '../settings/device-form';

/** How a new device is controlled: the types of the legacy wizard (`#newDeviceType`). */
export type DeviceKind = 'IR' | 'BT' | 'MQTT' | 'HTTP' | 'TCP' | 'Combined' | 'plugin';

/** The kinds the wizard lists before the plugins' own types. */
export const BASIC_KINDS = ['IR', 'BT', 'MQTT', 'HTTP', 'TCP', 'Combined'] as const;

export interface DeviceDraft {
  kind: DeviceKind | null;
  name: string;
  manufacturer: string;
  model: string;
  icon: string;
  /** Infrared emitter port mask (`0..127`); default `IR_PORTS_ALL` (all outputs). */
  controlPort: number;
  /** A Combined device's transports, in the order ticked: the first is its default. */
  transports: CombinedTransport[];
  /** The plugin of a plugin device, or those of a Combined device's plugin transport. */
  plugins: string[];
  /** Each plugin's settings, by plugin id. */
  config: Record<string, Record<string, ConfigValue>>;
}

export function newDeviceDraft(): DeviceDraft {
  return {
    kind: null,
    name: '',
    manufacturer: '',
    model: '',
    // The legacy wizard's first icon.
    icon: 'tv',
    controlPort: IR_PORTS_ALL,
    transports: [],
    plugins: [],
    config: {},
  };
}

/** Whether the draft differs from the one the wizard opened with. */
export function draftChanged(draft: DeviceDraft, initial: DeviceDraft): boolean {
  return JSON.stringify(draft) !== JSON.stringify(initial);
}

/** The name the plugin gives its device type. */
export function pluginTypeName(
  plugin: Pick<InstalledPlugin, 'id' | 'name' | 'device_definition'>,
): string {
  return plugin.device_definition?.display_name || plugin.name || plugin.id;
}

/** A plugin device's maker and model when left empty, as the legacy wizard fills them. */
export function pluginDefaults(plugin: InstalledPlugin): { manufacturer: string; model: string } {
  return {
    manufacturer: plugin.manifest?.author || plugin.name || 'Community',
    model: plugin.device_definition?.device_type || plugin.id,
  };
}

/** Makes the draft a device of the plugin's type, its settings at their defaults. */
export function choosePlugin(draft: DeviceDraft, plugin: InstalledPlugin): void {
  draft.kind = 'plugin';
  draft.plugins = [plugin.id];
  draft.config = { [plugin.id]: { ...defaultConfig(plugin), ...draft.config[plugin.id] } };
  if (draft.name.trim() === '') draft.name = pluginTypeName(plugin);
}

/** Adds or removes a plugin of a Combined device's plugin transport. */
export function togglePlugin(draft: DeviceDraft, plugin: InstalledPlugin, on: boolean): void {
  draft.plugins = on
    ? [...new Set([...draft.plugins, plugin.id])]
    : draft.plugins.filter((id) => id !== plugin.id);
  if (on) draft.config[plugin.id] ??= defaultConfig(plugin);
}

export type DraftField = 'name' | 'manufacturer' | 'model' | 'transports' | 'plugins';

/** What keeps the draft from being created, by field. */
export function draftErrors(draft: DeviceDraft): Partial<Record<DraftField, MessageKey>> {
  const errors: Partial<Record<DraftField, MessageKey>> = {};
  if (draft.name.trim() === '') errors.name = 'device_new.name_required';
  else if (deviceNameTooLong(draft.name.trim())) errors.name = 'device_new.name_too_long';
  // A plugin device takes the plugin's maker and type when they are left empty.
  if (draft.kind !== 'plugin') {
    if (draft.manufacturer.trim() === '') errors.manufacturer = 'device_new.manufacturer_required';
    if (draft.model.trim() === '') errors.model = 'device_new.model_required';
  }
  if (draft.kind === 'Combined') {
    if (draft.transports.length === 0) errors.transports = 'device_new.transports_required';
    else if (draft.transports.includes('plugin') && draft.plugins.length === 0) {
      errors.plugins = 'device_new.plugin_required';
    }
  }
  return errors;
}

/**
 * The first plugin the device would be sent with that `plugins`, the installed ones, lack: one
 * removed since it was chosen. The Hub would store such a device without its plugin.
 */
export function missingPlugin(
  draft: DeviceDraft,
  plugins: readonly InstalledPlugin[],
): string | undefined {
  const sent =
    draft.kind === 'plugin' || (draft.kind === 'Combined' && draft.transports.includes('plugin'));
  return sent ? draft.plugins.find((id) => !plugins.some((plugin) => plugin.id === id)) : undefined;
}

/**
 * Unticks the plugins of a Combined device that are no longer installed: their chips are gone, so
 * the device goes on with those left. A plugin device keeps its plugin, its type.
 */
export function dropRemovedPlugins(draft: DeviceDraft, plugins: readonly InstalledPlugin[]): void {
  if (draft.kind !== 'Combined') return;
  draft.plugins = draft.plugins.filter((id) => plugins.some((plugin) => plugin.id === id));
}

/**
 * The commands a new Bluetooth device starts with, as HID usages (android-app, the legacy
 * wizard): the keys every Bluetooth TV box and console answers.
 */
export const BT_COMMANDS: readonly (readonly [string, string])[] = [
  ['Power', 'HID:01:0081'],
  ['Select', 'HID:07:0028'],
  ['DirectionUp', 'HID:07:0052'],
  ['DirectionDown', 'HID:07:0051'],
  ['DirectionLeft', 'HID:07:0050'],
  ['DirectionRight', 'HID:07:004F'],
  ['Back', 'HID:07:0029'],
  ['Home', 'HID:07:004A'],
  ['Menu', 'HID:07:0076'],
  ['VolumeUp', 'HID:0C:00E9'],
  ['VolumeDown', 'HID:0C:00EA'],
  ['Mute', 'HID:0C:00E2'],
  ['Play', 'HID:0C:00B0'],
  ['Pause', 'HID:0C:00B1'],
  ['Connect', 'HID:00:0000'],
  ['Disconnect', 'HID:00:0000'],
];

/** The commands a new MQTT device starts with: one pulse each on its topic (docs/API.md 8.1). */
export const MQTT_COMMANDS: readonly string[] = [
  'PowerToggle',
  'VolumeUp',
  'VolumeDown',
  'Mute',
  'Play',
  'Pause',
  'DirectionUp',
  'DirectionDown',
  'DirectionLeft',
  'DirectionRight',
  'Select',
];

const coded = (name: string, code: string): DeviceCommand => ({ name, keyCode: code, raw: code });

/**
 * The `POST /api/device-save` body for the draft (docs/API.md 3.2, 3.10), its starting commands
 * included, so the device is created in one write. `plugins`: the installed plugins.
 */
export function deviceRequest(draft: DeviceDraft, plugins: readonly InstalledPlugin[]): NewDevice {
  const picked = draft.plugins.flatMap((id) => plugins.find((plugin) => plugin.id === id) ?? []);
  const first = picked[0];
  const typed = {
    name: draft.name.trim(),
    manufacturer: draft.manufacturer.trim(),
    model: draft.model.trim(),
    icon: draft.icon,
  };

  if (draft.kind === 'plugin' && first) {
    const defaults = pluginDefaults(first);
    return {
      ...typed,
      manufacturer: typed.manufacturer || defaults.manufacturer,
      model: typed.model || defaults.model,
      type: `plugin:${first.id}`,
      plugin: first.id,
      config: configValues(first, draft.config[first.id]),
      commands: pluginDefaultCommands(first.id, first.device_definition),
    };
  }

  if (draft.kind === 'Combined') {
    const usesPlugin = draft.transports.includes('plugin') && first !== undefined;
    const configs = Object.fromEntries(
      picked.map((plugin) => [plugin.id, configValues(plugin, draft.config[plugin.id])]),
    );
    const commands = usesPlugin
      ? picked.flatMap((plugin) => pluginCombinedCommands(plugin.id, plugin.device_definition))
      : [];
    return {
      ...typed,
      type: 'Combined',
      transports: draft.transports,
      ...(draft.transports.includes('ir') &&
        draft.controlPort !== IR_PORTS_ALL && { controlPort: draft.controlPort }),
      ...(usesPlugin && { plugin: first.id, plugins: configs, config: configs[first.id] }),
      ...(draft.transports.includes('mqtt') && {
        mqttTopic: mqttButtonTopic(typed.name),
        mqttPulseMs: 1000,
      }),
      ...(commands.length > 0 && { commands }),
    };
  }

  if (draft.kind === 'BT') {
    return { ...typed, type: 'BT', commands: BT_COMMANDS.map(([name, code]) => coded(name, code)) };
  }
  if (draft.kind === 'MQTT') {
    return {
      ...typed,
      type: 'MQTT',
      mqttEnabled: true,
      mqttTopic: mqttButtonTopic(typed.name),
      mqttPulseMs: 1000,
      commands: MQTT_COMMANDS.map((name) => coded(name, `G:MQTT:${name}`)),
    };
  }
  // Infrared, HTTP and TCP devices start empty: their codes and connection come next.
  return {
    ...typed,
    type: draft.kind ?? 'IR',
    ...(draft.kind === 'IR' &&
      draft.controlPort !== IR_PORTS_ALL && { controlPort: draft.controlPort }),
  };
}
