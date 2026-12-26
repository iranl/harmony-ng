import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import {
  commandOf,
  deviceTransports,
  POWER_NAMES,
  type DeviceChanges,
} from '../../../lib/services/devices';
import type {
  ActivityStep,
  Device,
  StateProbe,
  StateSource,
  StoredSequence,
} from '../../../lib/services/types';
import { commandStep, readSequence, stepKind } from '../../activities/sequence';
import {
  filledInputs,
  hasInputMenu,
  hasInputProblems,
  inputCommands,
  inputProblems,
  readInputs,
  type InputRow,
} from './device-inputs';

/**
 * A device's settings as its settings page edits them (docs/API.md 3.2, 3.10, 13), and what a
 * save sends: only the settings that differ from what the Hub stored, since a field left out keeps
 * its stored value. Values the Hub stores as "its default" (a delay or `pressMinRepeats`
 * missing, `btReconnectDelaySec` -1, `btReconnectDurationSec` 0) are shown as the value that
 * default gives, so an untouched form sends nothing.
 */

/** The three waits before a command a program sends, in ms (docs/API.md 3.2). */
export const DELAY_MS = { min: 0, max: 10000 } as const;
export const POWER_ON_DELAY_MS = { min: 0, max: 120000 } as const;
/** The waits the Hub uses for a device that has none stored, in ms (config_store.c). */
const HUB_DELAYS_MS = {
  interDeviceDelay: 500,
  interKeyDelay: 100,
  holdInterKeyDelay: 200,
  powerOnDelay: 1500,
} as const;
/** Frames a press sends after the first; the Hub sends 3 without a value. */
export const PRESS_REPEATS = { min: 0, max: 20, hubDefault: 3 } as const;
/** The legacy page's bounds, and 0 for no limit; without a value the Hub has none and waits 2 s after the trigger (hw_action.c). */
export const BT_DURATION_S = { min: 0, max: 120, hubDefault: 0 } as const;
export const BT_DELAY_S = { min: 0, max: 60, hubDefault: 2 } as const;

/** The blasters a port mask drives (docs/API.md 3.1), in the legacy list's order. */
export const CONTROL_PORTS = [0, 7, 1, 2, 4, 3, 5, 6] as const;

/** Every output of the Hub (docs/API.md 3.1): on a three-output Hub the same as 7. */
export const IR_PORTS_ALL = 0x7f;
/** "RF remote" (docs/API.md 5.2b): a screen remote sends the command from its own emitter. */
export const IR_PORT_REMOTE = 0x80;

/** Whether a paired remote sends IR itself (`ir_tx` in `GET /api/rf/status`). */
export function anyRemoteSendsIr(
  slots: { active: boolean; ir_tx?: boolean }[] | undefined,
): boolean {
  return !!slots?.some((s) => s.active && s.ir_tx);
}

/** The name of each IR output, by mask bit: the Hub's emitters, then its jacks (a Hub Pro 2400 has 6). */
export function irPortLabels(outputs: number): string[] {
  const jacks = Math.max(0, Math.min(outputs, 7) - 1);
  return [
    t('device_settings.output_hub'),
    ...Array.from({ length: jacks }, (_, i) => t('device_settings.output_jack', { n: i + 1 })),
  ];
}

/**
 * How the Hub turns the device on and off when an activity needs it (orchestrator_queue.c):
 * `auto` with no steps of its own (PowerOn / PowerOff, else the toggle), the device's discrete
 * commands, its toggle, or steps of the user's.
 */
export type PowerMode = 'auto' | 'discrete' | 'toggle' | 'custom';

export type ProbeKind = 'device' | 'tcp' | 'url';

export interface DeviceForm {
  name: string;
  manufacturer: string;
  model: string;
  icon: string;
  transports: string[];
  /** The plugins of a combined device's plugin transport, its primary first. */
  plugins: string[];
  /** Each plugin's `config`, by plugin id. */
  pluginConfigs: Record<string, Record<string, unknown>>;
  controlPort: number;
  interDeviceDelay: number;
  interKeyDelay: number;
  holdInterKeyDelay: number;
  pressMinRepeats: number;
  /** A held infrared key steps once per hold of the remote instead of streaming. */
  repeatPerHold: boolean;
  powerOnDelay: number;
  isPowerAlwaysOn: boolean;
  powerMode: PowerMode;
  /** The custom steps, kept while another mode is tried. */
  powerOnSequence: ActivityStep[];
  powerOffSequence: ActivityStep[];
  hideOnRemote: boolean;
  hideInDevicesTab: boolean;
  btAutoReconnect: boolean;
  btReconnectDurationSec: number;
  btReconnectDelaySec: number;
  /** `<deviceId>:<command>`, or '' for any key sent to the device. */
  btTrigger: string;
  /** Advertised identity as typed: `0x000D` (hex) or `13` (decimal) gives the SDP vendor or
   * product id; empty leaves the Hub's default (docs/API.md 3.2). */
  btName: string;
  btVendorId: string;
  btProductId: string;
  stateSource: StateSource;
  probeKind: ProbeKind;
  probeHost: string;
  probePort: number;
  probeUrl: string;
  /** The inputs as typed: a save trims the names and leaves out the empty rows. */
  inputs: InputRow[];
}

/** What the page shows of a device, by how the Hub reaches it. */
export interface DeviceKinds {
  /** A Home Assistant device: the Hub takes only a few fields of it (docs/API.md 3.2). */
  ha: boolean;
  combined: boolean;
  ir: boolean;
  bluetooth: boolean;
  /** Has its own HTTP or TCP connection a probe can use. */
  network: boolean;
}

export function deviceKinds(device: Device): DeviceKinds {
  const transports = deviceTransports(device);
  const combined = device.type === 'Combined';
  return {
    ha: device.type === 'HomeAssistant',
    combined,
    ir: transports.includes('ir'),
    bluetooth: transports.includes('bluetooth'),
    network: combined
      ? (device.transports ?? []).some((name) => name === 'http' || name === 'tcp')
      : device.type === 'HTTP' || device.type === 'TCP',
  };
}

const same = (a: string | undefined, b: string) => a?.toLowerCase() === b.toLowerCase();

/** The device's own command named one of `names`, case ignored. */
function ownCommand(device: Device, names: readonly string[]): string | undefined {
  return device.commands.map(commandOf).find((command) => names.some((n) => same(command.name, n)))
    ?.name;
}

/** The single steps a discrete or toggle mode stores, or null when the device lacks the commands. */
export function powerModeSteps(
  device: Device,
  mode: 'discrete' | 'toggle',
): { on: ActivityStep[]; off: ActivityStep[] } | null {
  const [onNames, offNames] =
    mode === 'toggle'
      ? [POWER_NAMES.toggle, POWER_NAMES.toggle]
      : [POWER_NAMES.on, POWER_NAMES.off];
  const on = ownCommand(device, onNames);
  const off = ownCommand(device, offNames);
  return on && off
    ? { on: [commandStep(device.id, on)], off: [commandStep(device.id, off)] }
    : null;
}

/**
 * A power sequence as the page edits it. The Hub sends a power step to the device itself whatever
 * device the step names (`parse_steps()`, config_store.c): "0" for one saved without a device, as
 * migrated devices have them, or another device's id, as older legacy saves left. Every step names
 * the device here, as on the legacy page.
 */
function powerSequence(device: Device, stored: StoredSequence | undefined): ActivityStep[] {
  return readSequence(stored).map((step) =>
    stepKind(step) === 'command' ? { ...step, deviceId: device.id } : step,
  );
}

/** Steps as text that does not depend on key order: the Hub writes `command` before `deviceId`. */
function stepsText(steps: readonly ActivityStep[]): string {
  return JSON.stringify(
    steps.map((step) =>
      Object.fromEntries(Object.entries(step).sort(([a], [b]) => (a < b ? -1 : 1))),
    ),
  );
}

/**
 * Whether stored steps are the steps a mode stores. The legacy power dialog also saves the id of
 * the command picked, and on a combined device its transport and plugin: those of one of the
 * device's own commands of that name are the mode's step still. Anything else (a hold, another
 * command) is not.
 */
function sameSteps(device: Device, stored: ActivityStep[], steps: ActivityStep[]): boolean {
  return (
    stored.length === steps.length &&
    stored.every((step, index) => {
      const { commandId, transport, plugin, ...plain } = step;
      return (
        stepsText([plain]) === stepsText([steps[index]]) &&
        device.commands
          .map(commandOf)
          .some(
            (command) =>
              command.name === step.command &&
              (commandId === undefined || String(command.id) === commandId) &&
              (transport === undefined || command.transport === transport) &&
              (plugin === undefined || command.plugin === plugin),
          )
      );
    })
  );
}

/** The mode the steps are; steps that carry more than a mode stores are custom, kept as they are. */
export function powerMode(device: Device, on: ActivityStep[], off: ActivityStep[]): PowerMode {
  if (on.length === 0 && off.length === 0) return 'auto';
  const modes = ['discrete', 'toggle'] as const;
  const mode = modes.find((each) => {
    const steps = powerModeSteps(device, each);
    return steps && sameSteps(device, on, steps.on) && sameSteps(device, off, steps.off);
  });
  return mode ?? 'custom';
}

/** What `auto` sends: the discrete commands, else the toggle, else nothing (orchestrator_queue.c). */
export function autoPower(device: Device): 'discrete' | 'toggle' | 'none' {
  if (ownCommand(device, POWER_NAMES.on) || ownCommand(device, POWER_NAMES.off)) return 'discrete';
  return ownCommand(device, POWER_NAMES.toggle) ? 'toggle' : 'none';
}

function triggerOf(device: Device): string {
  const command = device.btTriggerCommandName ?? '';
  if (!command) return '';
  // Older files keep `<device>:<command>` in the command name (hw_action.c reads both).
  return device.btTriggerDeviceId ? `${device.btTriggerDeviceId}:${command}` : command;
}

/** A stored SDP vendor or product id as the field shows it: `0x000D`. */
function btIdText(value: number | undefined): string {
  if (value === undefined || value === null) return '';
  return `0x${value.toString(16).toUpperCase().padStart(4, '0')}`;
}

/** A control character or DEL, not a tab or newline either: what a Bluetooth name refuses. */
function hasControlChars(s: string): boolean {
  for (let i = 0; i < s.length; i++) {
    const c = s.charCodeAt(i);
    if (c < 0x20 || c === 0x7f) return true;
  }
  return false;
}

/** What the field holds as the Hub takes it (hub_bt_identity_id_from_str: `0x` and hex digits,
 * or decimal digits, up to 0xFFFF): null when empty (default), undefined when unusable. */
export function btIdValue(text: string): number | null | undefined {
  const trimmed = text.trim();
  if (!trimmed) return null;
  const hex = /^0[xX]([0-9a-f]{1,4})$/i.exec(trimmed);
  if (hex) return parseInt(hex[1], 16);
  const dec = /^[0-9]{1,5}$/.exec(trimmed);
  if (!dec) return undefined;
  const value = parseInt(dec[0], 10);
  return value <= 0xffff ? value : undefined;
}

/** Each plugin's settings: a combined device's `plugins`, or a plugin device's `config`. */
function pluginConfigs(device: Device): Record<string, Record<string, unknown>> {
  const configs: Record<string, Record<string, unknown>> = {};
  for (const [id, config] of Object.entries(device.plugins ?? {})) configs[id] = { ...config };
  const config = device.config;
  if (device.plugin && !configs[device.plugin]) {
    configs[device.plugin] =
      config && typeof config === 'object' ? { ...(config as Record<string, unknown>) } : {};
  }
  return configs;
}

function probeFields(probe: StateProbe | undefined) {
  if (probe && 'url' in probe) {
    return { probeKind: 'url' as const, probeHost: '', probePort: 80, probeUrl: probe.url };
  }
  if (probe) {
    return {
      probeKind: 'tcp' as const,
      probeHost: probe.host,
      probePort: probe.port,
      probeUrl: '',
    };
  }
  return { probeKind: 'device' as const, probeHost: '', probePort: 80, probeUrl: 'http://' };
}

export function deviceForm(device: Device): DeviceForm {
  const powerOnSequence = powerSequence(device, device.powerOnSequence);
  const powerOffSequence = powerSequence(device, device.powerOffSequence);
  const delay = device.btReconnectDelaySec ?? -1;
  return {
    name: device.name,
    manufacturer: device.manufacturer ?? '',
    model: device.model ?? '',
    icon: device.icon ?? '',
    transports: [...(device.transports ?? [])],
    plugins: [
      ...new Set([device.plugin, ...Object.keys(device.plugins ?? {})].filter(Boolean)),
    ] as string[],
    pluginConfigs: pluginConfigs(device),
    controlPort: device.controlPort ?? 7,
    interDeviceDelay: device.interDeviceDelay ?? HUB_DELAYS_MS.interDeviceDelay,
    interKeyDelay: device.interKeyDelay ?? HUB_DELAYS_MS.interKeyDelay,
    holdInterKeyDelay: device.holdInterKeyDelay ?? HUB_DELAYS_MS.holdInterKeyDelay,
    pressMinRepeats: device.pressMinRepeats ?? PRESS_REPEATS.hubDefault,
    repeatPerHold: device.repeatPerHold === true,
    powerOnDelay: device.powerOnDelay ?? HUB_DELAYS_MS.powerOnDelay,
    isPowerAlwaysOn: device.isPowerAlwaysOn === true,
    powerMode: powerMode(device, powerOnSequence, powerOffSequence),
    powerOnSequence,
    powerOffSequence,
    hideOnRemote: device.hideOnRemote === true,
    hideInDevicesTab: device.hideInDevicesTab === true,
    btAutoReconnect: device.btAutoReconnect !== 0,
    btReconnectDurationSec:
      (device.btReconnectDurationSec ?? 0) > 0
        ? device.btReconnectDurationSec!
        : BT_DURATION_S.hubDefault,
    btReconnectDelaySec: delay >= 0 ? delay : BT_DELAY_S.hubDefault,
    btTrigger: triggerOf(device),
    btName: device.btName ?? '',
    btVendorId: btIdText(device.btVendorId),
    btProductId: btIdText(device.btProductId),
    stateSource: device.stateSource ?? 'assumed',
    ...probeFields(device.stateProbe),
    inputs: readInputs(device),
  };
}

/** The steps a save stores for the form's power mode. */
function powerSequences(
  device: Device,
  form: DeviceForm,
): { on: ActivityStep[]; off: ActivityStep[] } {
  if (form.powerMode === 'auto') return { on: [], off: [] };
  if (form.powerMode === 'custom') return { on: form.powerOnSequence, off: form.powerOffSequence };
  // The stored steps of that mode keep the command id, transport and plugin they were saved with.
  const on = powerSequence(device, device.powerOnSequence);
  const off = powerSequence(device, device.powerOffSequence);
  if (powerMode(device, on, off) === form.powerMode) return { on, off };
  return powerModeSteps(device, form.powerMode) ?? { on: [], off: [] };
}

function stateProbe(form: DeviceForm): StateProbe | null {
  if (form.stateSource !== 'probe' || form.probeKind === 'device') return null;
  return form.probeKind === 'url'
    ? { url: form.probeUrl.trim() }
    : { host: form.probeHost.trim(), port: form.probePort };
}

const json = (value: unknown) => JSON.stringify(value ?? null);

/** The order the device listed its transports in, the ones ticked since after them. */
export function orderedTransports(stored: readonly string[], ticked: readonly string[]): string[] {
  return [
    ...stored.filter((name) => ticked.includes(name)),
    ...ticked.filter((name) => !stored.includes(name)),
  ];
}

/** What a save sends: the settings that differ from what the Hub stored, as it stores them. */
export function formChanges(device: Device, form: DeviceForm): DeviceChanges {
  const kinds = deviceKinds(device);
  const stored = deviceForm(device);
  const changes: DeviceChanges = {};
  const changed = <K extends keyof DeviceForm>(field: K) =>
    json(form[field]) !== json(stored[field]);

  if (!kinds.ha) {
    for (const field of ['name', 'manufacturer', 'model'] as const) {
      // The Hub keeps spaces around a stored name: only a name typed here is trimmed.
      if (form[field].trim() !== stored[field].trim()) changes[field] = form[field].trim();
    }
  }
  if (changed('icon')) changes.icon = form.icon;
  for (const field of [
    'interDeviceDelay',
    'interKeyDelay',
    'powerOnDelay',
    'isPowerAlwaysOn',
    'hideOnRemote',
    'hideInDevicesTab',
  ] as const) {
    if (changed(field)) Object.assign(changes, { [field]: form[field] });
  }
  if (!kinds.ha && changed('holdInterKeyDelay')) changes.holdInterKeyDelay = form.holdInterKeyDelay;
  if (kinds.ir) {
    if (changed('controlPort')) changes.controlPort = form.controlPort;
    if (changed('pressMinRepeats')) changes.pressMinRepeats = form.pressMinRepeats;
    if (changed('repeatPerHold')) changes.repeatPerHold = form.repeatPerHold;
  }

  const sequences = powerSequences(device, form);
  if (
    stepsText(sequences.on) !== stepsText(stored.powerOnSequence) ||
    stepsText(sequences.off) !== stepsText(stored.powerOffSequence)
  ) {
    changes.powerOnSequence = sequences.on;
    changes.powerOffSequence = sequences.off;
  }

  if (kinds.combined && (changed('transports') || changed('plugins'))) {
    changes.transports = orderedTransports(stored.transports, form.transports);
  }
  if (kinds.combined) {
    // `plugins` is the whole list (docs/API.md 3.10), `plugin` its primary. A plugin transport
    // taken off the list keeps its plugins on the Hub, ready to be ticked again.
    if (
      form.transports.includes('plugin') &&
      (changed('transports') || changed('plugins') || changed('pluginConfigs'))
    ) {
      changes.plugin = form.plugins[0];
      changes.plugins = Object.fromEntries(
        form.plugins.map((id) => [id, form.pluginConfigs[id] ?? {}]),
      );
    }
  } else if (device.plugin && changed('pluginConfigs')) {
    changes.config = form.pluginConfigs[device.plugin] ?? {};
  }

  if (kinds.bluetooth) {
    if (changed('btAutoReconnect')) changes.btAutoReconnect = form.btAutoReconnect ? 1 : 0;
    if (changed('btReconnectDurationSec')) {
      changes.btReconnectDurationSec = form.btReconnectDurationSec;
    }
    if (changed('btReconnectDelaySec')) changes.btReconnectDelaySec = form.btReconnectDelaySec;
    if (changed('btTrigger')) {
      const split = form.btTrigger.indexOf(':');
      changes.btTriggerDeviceId = split > 0 ? form.btTrigger.slice(0, split) : '';
      changes.btTriggerCommandName = form.btTrigger.slice(split + 1);
    }
    if (changed('btName')) changes.btName = form.btName.trim() || null;
    if (changed('btVendorId')) changes.btVendorId = btIdValue(form.btVendorId) ?? null;
    if (changed('btProductId')) changes.btProductId = btIdValue(form.btProductId) ?? null;
  }

  if (!kinds.ha) {
    if (changed('stateSource')) changes.stateSource = form.stateSource;
    // The Hub keeps a probe under any source: one stored under another source stays until the
    // source or the target is changed here.
    const probeEdited = (
      ['stateSource', 'probeKind', 'probeHost', 'probePort', 'probeUrl'] as const
    ).some(changed);
    if (form.stateSource === 'probe' || probeEdited) {
      const probe = stateProbe(form);
      if (json(probe) !== json(device.stateProbe)) changes.stateProbe = probe;
    }
    // The whole list replaces the stored one; left out, the Hub keeps it (and follows renames).
    const inputs = filledInputs(form.inputs);
    if (json(inputs) !== json(filledInputs(stored.inputs))) changes.inputs = inputs;
  }
  return changes;
}

/** The form's first problem, which keeps it from being saved; null when it can be saved. */
export function formProblem(device: Device, form: DeviceForm): MessageKey | null {
  const kinds = deviceKinds(device);
  if (!kinds.ha && form.name.trim() === '') return 'device_settings.name_required';
  if (kinds.combined) {
    if (form.transports.length === 0) return 'device_settings.transport_required';
    if (form.transports.includes('plugin') && form.plugins.length === 0) {
      return 'device_settings.plugin_required';
    }
  }
  if (form.powerMode === 'custom') {
    const steps = [...form.powerOnSequence, ...form.powerOffSequence];
    if (steps.some((step) => stepKind(step) === 'command' && !step.command)) {
      return 'device_settings.step_command_required';
    }
  }
  const inputs = inputProblems(form.inputs, inputCommands(device), hasInputMenu(device));
  if (!kinds.ha && hasInputProblems(inputs)) {
    return 'device_inputs.invalid';
  }
  if (kinds.bluetooth) {
    if (form.btVendorId.trim() && btIdValue(form.btVendorId) === undefined) {
      return 'device_settings.bt_id_invalid';
    }
    if (form.btProductId.trim() && btIdValue(form.btProductId) === undefined) {
      return 'device_settings.bt_id_invalid';
    }
    const name = form.btName.trim();
    if (name && (new TextEncoder().encode(name).length > 63 || hasControlChars(name))) {
      return 'device_settings.bt_name_invalid';
    }
  }
  if (form.stateSource === 'probe') {
    if (form.probeKind === 'device' && !kinds.network)
      return 'device_settings.probe_target_required';
    if (form.probeKind === 'tcp') {
      if (!/^[A-Za-z0-9._-]+$/.test(form.probeHost.trim())) {
        return 'device_settings.probe_host_invalid';
      }
      if (!Number.isInteger(form.probePort) || form.probePort < 1 || form.probePort > 65535) {
        return 'device_settings.probe_port_invalid';
      }
    }
    if (
      form.probeKind === 'url' &&
      !/^http:\/\/[^\s/:]+(:\d+)?(\/\S*)?$/.test(form.probeUrl.trim())
    ) {
      return 'device_settings.probe_url_invalid';
    }
  }
  return null;
}
