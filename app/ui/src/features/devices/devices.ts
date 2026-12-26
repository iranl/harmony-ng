import type { StatusTone } from '../../lib/components/StatusDot.svelte';
import { formatNumber, t, type MessageKey } from '../../lib/i18n/index.svelte';
import {
  combinedTransport,
  commandIndex,
  commandOf,
  deviceTransports,
  type DeviceTransport,
} from '../../lib/services/devices';
import type { RadioOption } from '../../lib/components/RadioGroup.svelte';
import { isMacro } from '../../lib/services/commands';
import {
  codePlugin,
  commandCode,
  LINK_NAMES,
  sentOverBluetooth,
  unansweredCode,
} from './command-codes';
import type { HubStore } from '../../lib/services/hub.svelte';
import type { NetTransport } from '../../lib/services/net-devices';
import { isRecord } from '../../lib/util/guards';
import { deviceHost } from '../remote/bt-keys';
import { flagOn } from './plugin-config';
import type {
  CommandClass,
  Device,
  DeviceCommand,
  DeviceStateEntry,
  StateSource,
} from '../../lib/services/types';

const TRANSPORT_LABELS: Readonly<Record<DeviceTransport, MessageKey>> = {
  ir: 'devices.transport_ir',
  bluetooth: 'devices.transport_bluetooth',
  network: 'devices.transport_network',
  mqtt: 'devices.transport_mqtt',
  plugin: 'devices.transport_plugin',
  ha: 'devices.transport_ha',
};

/**
 * The transports a Combined device can tick (docs/API.md 3.10). `ha` is not offered: its commands
 * point at a Home Assistant device's commands, which the integration exports (12.3).
 */
export const COMBINED_TRANSPORTS = ['ir', 'bt', 'http', 'tcp', 'mqtt', 'plugin'] as const;
export type CombinedTransport = (typeof COMBINED_TRANSPORTS)[number];

/** Their names, as the badges give them, but HTTP and TCP apart where the badge says Network. */
const COMBINED_TRANSPORT_LABELS: Readonly<Record<CombinedTransport, MessageKey>> = {
  ir: 'devices.transport_ir',
  bt: 'devices.transport_bluetooth',
  http: 'devices.transport_http',
  tcp: 'devices.transport_tcp',
  mqtt: 'devices.transport_mqtt',
  plugin: 'devices.transport_plugin',
};

export function combinedTransportLabel(transport: CombinedTransport): string {
  return t(COMBINED_TRANSPORT_LABELS[transport]);
}

/** A transport a combined device's chips offer: the ones it can tick, and `ha` its commands may name. */
export type ChoiceTransport = CombinedTransport | 'ha';

function isChoiceTransport(name: string): name is ChoiceTransport {
  return combinedTransport(name) !== undefined;
}

function choiceLabel(transport: ChoiceTransport): string {
  return transport === 'ha' ? t('devices.transport_ha') : combinedTransportLabel(transport);
}

/** The plugins of a combined device: its `plugins` map, else its one `plugin` (docs/API.md 3.10). */
export function devicePlugins(device: Device): string[] {
  if (isRecord(device.plugins) && Object.keys(device.plugins).length > 0) {
    return Object.keys(device.plugins);
  }
  return typeof device.plugin === 'string' && device.plugin ? [device.plugin] : [];
}

/**
 * The plugin id a device names as `plugin` or as a `plugin:<id>` type (net_device.h,
 * `device_command_plugin_id`), else none.
 */
function ownPlugin(device: Device): string {
  if (typeof device.plugin === 'string' && device.plugin)
    return device.plugin.replace(/^plugin:/i, '');
  return /^plugin:(.+)$/i.exec(device.type ?? '')?.[1] ?? '';
}

/** Whether a device has that plugin, as the Hub's `device_has_plugin_id` reads it (net_device.h). */
function hasPlugin(device: Device, plugin: string): boolean {
  if (!plugin) return false;
  return (
    (isRecord(device.plugins) && Object.hasOwn(device.plugins, plugin)) ||
    ownPlugin(device) === plugin
  );
}

/**
 * One transport of a combined device, the list and the editors work on (legacy
 * `#combinedTransportRow`): each plugin apart when it has several. Its `transport` and `plugin`
 * are what a new command is saved with.
 */
export interface TransportChoice {
  readonly transport: ChoiceTransport;
  readonly plugin?: string;
  readonly label: string;
}

/**
 * The transports a combined device lists, in its order, `ha` included (its commands are sent since
 * #553); none for another device. The raw name stays, so HTTP and TCP keep a chip each.
 */
export function transportChoices(device: Device): TransportChoice[] {
  if (device.type !== 'Combined') return [];
  const plugins = devicePlugins(device);
  return (device.transports ?? []).filter(isChoiceTransport).flatMap((transport) =>
    transport === 'plugin' && plugins.length > 1
      ? plugins.map((plugin) => ({
          transport,
          plugin,
          label: t('commands.plugin_transport', { plugin }),
        }))
      : [{ transport, label: choiceLabel(transport) }],
  );
}

/** The transport a new command goes over on a device of one kind. */
const OWN_CHOICES: Readonly<Partial<Record<DeviceTransport, CombinedTransport>>> = {
  ir: 'ir',
  bluetooth: 'bt',
  mqtt: 'mqtt',
  plugin: 'plugin',
};

/**
 * The transports a new command of the device can go over: a combined device's, else the one of
 * its kind; none for a Home Assistant device, whose commands the integration exports (12.3).
 */
export function addChoices(device: Device): TransportChoice[] {
  if (device.type === 'Combined') return transportChoices(device);
  const kind = deviceTransports(device)[0];
  const transport =
    kind === 'network' ? (device.type === 'TCP' ? 'tcp' : 'http') : OWN_CHOICES[kind];
  return transport ? [{ transport, label: combinedTransportLabel(transport) }] : [];
}

export function choiceKey({ transport, plugin }: TransportChoice): string {
  return plugin ? `${transport}:${plugin}` : transport;
}

/** A pick while the device still offers it among several, else none. */
export function keptChoice(
  choices: readonly TransportChoice[],
  picked: TransportChoice | null,
): TransportChoice | null {
  if (picked === null || choices.length < 2) return null;
  const key = choiceKey(picked);
  return choices.find((choice) => choiceKey(choice) === key) ?? null;
}

/**
 * Whether a combined device's command sits on that transport, in the slot the Hub gives it
 * (`slotOf`): its own, or the device's first for one that names none (3.10). A sequence sits on none.
 */
export function onTransport(
  device: Device,
  command: DeviceCommand,
  choice: TransportChoice,
): boolean {
  return (
    slotOf(device, command) === choice.transport &&
    (choice.plugin === undefined || commandPlugin(device, command) === choice.plugin)
  );
}

/** A plugin command's infrared alternative (docs/API.md 3.5): its code, and the setting that turns it on. */
export interface IrAlternative {
  readonly code: string;
  readonly field: string;
  /** The setting is on: the command goes out as infrared. */
  readonly on: boolean;
}

/**
 * The infrared alternative of a command, read against the settings of its plugin: on a combined
 * device its own plugin's, else the device's (legacy `plugin_fields.js`, `irAltBadgeHtml`). On a
 * combined device it is never on for a command the Hub refuses first (hw_action.c): one off the
 * plugin slot, its transport unlisted included, or whose plugin the device does not have.
 */
export function irAlternative(device: Device, command: DeviceCommand): IrAlternative | null {
  const { irKeyCode: code, irWhen: field } = command;
  if (typeof code !== 'string' || !code || typeof field !== 'string' || !field) return null;
  if (device.type === 'Combined') {
    const plugin = commandPlugin(device, command);
    if (slotOf(device, command) !== 'plugin' || !hasPlugin(device, plugin)) {
      return { code, field, on: false };
    }
    const own = isRecord(device.plugins) ? device.plugins[plugin] : undefined;
    return { code, field, on: flagIn(isRecord(own) ? own : device.config, field) };
  }
  return { code, field, on: flagIn(device.config, field) };
}

function flagIn(config: unknown, field: string): boolean {
  return isRecord(config) && flagOn(config[field]);
}

/** The badge of a device row: its transports, primary first ("Network · IR" when combined). */
export function transportBadge(device: Device): string {
  return deviceTransports(device)
    .map((transport) => t(TRANSPORT_LABELS[transport]))
    .join(' · ');
}

/**
 * Names a sequence as such, and the transport of a combined device's command, which may share its
 * name with another; a transport the app does not know gets no badge rather than a wrong one.
 */
export function commandBadge(device: Device, command: DeviceCommand): string | undefined {
  if (isMacro(command)) return t('commands.macro_badge');
  if (device.type !== 'Combined' || typeof command.transport !== 'string') return undefined;
  const transport = combinedTransport(command.transport);
  return transport && t(TRANSPORT_LABELS[transport]);
}

/** The commands the Hub adds to a Bluetooth device for its link, by name with case ignored. */
const LOCKED_NAMES: readonly string[] = ['connect', 'disconnect'];

/**
 * The transport a command goes over: on a combined device its own, or the device's first for
 * one that names none or one the app does not know (docs/API.md 3.10); on an infrared device,
 * Bluetooth for a command the Hub sends that way by its code or name.
 */
export function commandTransport(device: Device, command: DeviceCommand): DeviceTransport {
  if (device.type === 'Combined') {
    const own = typeof command.transport === 'string' && combinedTransport(command.transport);
    return own || deviceTransports(device)[0];
  }
  return sendsByCode(device) && sentOverBluetooth(command)
    ? 'bluetooth'
    : deviceTransports(device)[0];
}

/**
 * Which network protocol (`http` or `tcp`) a command uses, or `null` when it is not a network
 * command. On a Combined device, follows `command.transport`, else the device's first listed
 * transport (docs/API.md 3.10).
 */
export function commandNetTransport(device: Device, command: DeviceCommand): NetTransport | null {
  if (commandTransport(device, command) !== 'network') return null;
  if (device.type === 'Combined') {
    if (command.transport === 'http' || command.transport === 'tcp') return command.transport;
    const first = (device.transports ?? []).find((name) => combinedTransport(name));
    return first === 'tcp' ? 'tcp' : 'http';
  }
  return device.type === 'TCP' ? 'tcp' : 'http';
}

/**
 * Whether the Hub picks the sender of the device's commands by their code (an infrared device
 * that is not Combined): a command changes kind with its code. A combined device stores each
 * command's transport instead.
 */
export function sendsByCode(device: Device): boolean {
  return device.type !== 'Combined' && deviceTransports(device)[0] === 'ir';
}

/**
 * Connect and Disconnect of a Bluetooth device's link can be neither deleted nor renamed (legacy
 * `renderStudioCommandsList`): the Hub knows them by name and adds a missing one back, which it
 * does not for an infrared device's own (config_sanitize.c).
 */
export function isLockedCommand(device: Device, command: DeviceCommand): boolean {
  const link =
    device.type === 'Combined' ? commandTransport(device, command) : deviceTransports(device)[0];
  return LOCKED_NAMES.includes(command.name.toLowerCase()) && link === 'bluetooth';
}

/** The plugin a command goes to: its own, the one its code names, else the device's. */
export function commandPlugin(device: Device, command: DeviceCommand): string {
  if (typeof command.plugin === 'string' && command.plugin) return command.plugin;
  const named = codePlugin(command.keyCode || command.raw || '');
  if (named) return named;
  return ownPlugin(device);
}

/**
 * The slot of a combined device's command, as the Hub's `device_command_transport` gives it: a
 * sequence's own; the transport it names while the device lists it, none (one slot for all) once
 * unlisted; else the device's first, for a command naming no transport or one the Hub does not know.
 */
function slotOf(device: Device, command: DeviceCommand): string {
  if (isMacro(command)) return 'macro';
  const listed = (device.transports ?? []).filter((name) => combinedTransport(name));
  const own = command.transport;
  if (typeof own === 'string' && combinedTransport(own)) return listed.includes(own) ? own : '';
  return listed[0] ?? 'ir';
}

/**
 * How the Hub knows the device's state (docs/API.md 13.1): `assumed` too when the device lost the
 * Bluetooth host or the plugin its source needs (config_sanitize.c, `device_state_source`).
 */
export function stateSource(device: Device): StateSource {
  const source = device.stateSource ?? 'assumed';
  const lost =
    (source === 'bt_link' && !deviceHost(device)) || (source === 'plugin' && !device.plugin);
  return lost ? 'assumed' : source;
}

/**
 * Whether something can confirm that a command went out, so that an activity's step may wait for it
 * (docs/API.md 4.6; hw_action.c, `command_can_ack`): the Bluetooth host's link, an HTTP answer,
 * Home Assistant or a plugin; for a sequence, when one of its commands can. The Hub also takes a
 * wait that never gets an answer, which this leaves out: a link command, a plugin's infrared code.
 */
export function canConfirm(device: Device, command: DeviceCommand): boolean {
  if (isMacro(command)) {
    const commands = device.commands.map(commandOf);
    return (command.macroSteps ?? []).some((step) => {
      const target = commands[commandIndex(commands, step)];
      return target !== undefined && !isMacro(target) && canConfirm(device, target);
    });
  }
  const code = commandCode(command);
  if (unansweredCode(code) || irAlternative(device, command)?.on) return false;
  if (codePlugin(code)) return true;
  const transport =
    device.type === 'Combined'
      ? combinedTransport(slotOf(device, command))
      : commandTransport(device, command);
  if (transport === 'network') return commandNetTransport(device, command) === 'http';
  if (transport === 'bluetooth') return !LINK_NAMES.includes(command.name.toLowerCase());
  return transport === 'plugin' || transport === 'ha';
}

/**
 * Whether two commands of a combined device sit in one slot (config_sanitize.c,
 * `command_same_slot`): http and tcp apart; for plugins, by the plugin each resolves to, when both
 * resolve.
 */
function sameSlot(device: Device, a: DeviceCommand, b: DeviceCommand): boolean {
  const slot = slotOf(device, a);
  if (slot !== slotOf(device, b)) return false;
  if (slot !== 'plugin') return true;
  const [pa, pb] = [commandPlugin(device, a), commandPlugin(device, b)];
  return !pa || !pb || pa === pb;
}

/**
 * A name as the Hub compares names (config_sanitize.c, `command_names_same`): without `<`, `>`
 * and control characters, which it drops when storing one, and with A to Z folded as `strcasecmp`
 * does, accented letters kept apart.
 */
export function nameKey(name: string): string {
  // eslint-disable-next-line no-control-regex -- the Hub drops control characters
  const cleaned = name.trim().replace(/[<>\u0000-\u001f\u007f]/g, '');
  return cleaned.replace(/[A-Z]/g, (letter) => letter.toLowerCase());
}

/**
 * Whether a name for a command is another command's already: the Hub finds a command by its name,
 * cleaned and case ignored, so a send by name, or a step or key without an id, would reach only
 * one of them. On a device that is not Combined a name left as it opened is not checked, so a pair
 * the Hub already holds can still be saved. A combined device keeps one name per slot, which
 * `command` gives as it will be saved, and the Hub refuses any save that leaves a pair in a slot
 * (http_api_commands.c, `device_commands_duplicate`): there the name is always checked.
 */
export function nameTaken(device: Device, command: DeviceCommand, name: string): boolean {
  if (device.type !== 'Combined' && name.trim() === command.name.trim()) return false;
  const wanted = nameKey(name);
  return device.commands.map(commandOf).some(
    (other) =>
      nameKey(other.name) === wanted &&
      // Itself, by its id, else by the name it is stored under.
      (command.id === undefined ? other.name !== command.name : other.id !== command.id) &&
      (device.type !== 'Combined' || sameSlot(device, command, other)),
  );
}

/** The Hub refuses to change a Home Assistant device's commands: they come from its catalog (12.3). */
export function commandsEditable(device: Device): boolean {
  return device.type !== 'HomeAssistant';
}

const HOLD_CLASSES: Readonly<Record<CommandClass, MessageKey>> = {
  auto: 'commands.hold_class_auto',
  repeatable: 'commands.hold_class_repeatable',
  fire_once: 'commands.hold_class_fire_once',
};

/** How a held key repeats a command (docs/API.md 3.5): `auto` without an override. */
export function holdClassOf(command: DeviceCommand | null): CommandClass {
  const value = command?.commandClass;
  return value !== undefined && Object.hasOwn(HOLD_CLASSES, value) ? value : 'auto';
}

export function holdClassOptions(): RadioOption[] {
  return (Object.keys(HOLD_CLASSES) as CommandClass[]).map((value) => ({
    value,
    label: t(HOLD_CLASSES[value]),
  }));
}

/**
 * Under a command: its steps when it is a sequence, its hold behaviour when overridden, and
 * whether its infrared alternative is in use, which its lit badge also shows.
 */
export function commandDetails(device: Device, command: DeviceCommand): string[] {
  const holdClass = holdClassOf(command);
  const ir = irAlternative(device, command);
  return [
    ...(isMacro(command)
      ? [t('commands.macro_steps_count', { count: command.macroSteps?.length ?? 0 })]
      : []),
    ...(holdClass === 'auto' ? [] : [t(HOLD_CLASSES[holdClass])]),
    ...(ir ? [t(ir.on ? 'commands.ir_alt_on' : 'commands.ir_alt_off', { field: ir.field })] : []),
  ];
}

/** The controls of a Home Assistant command (docs/API.md 12.2). */
export const HA_KINDS = ['button', 'switch', 'slider', 'select'] as const;
export type HaKind = (typeof HA_KINDS)[number];

/**
 * The Home Assistant command a command is: its own on a `HomeAssistant` device, or the one a
 * Combined device's `ha` command points at (3.10), found in `devices` by the device id and
 * command key. Null for another command, and for one whose target `devices` does not hold.
 */
export function haCommand(
  device: Device,
  command: DeviceCommand,
  devices: readonly Device[],
): DeviceCommand | null {
  if (device.type === 'HomeAssistant') return command;
  const target = command.transport === 'ha' && isRecord(command.ha) ? command.ha : null;
  if (!target?.device || !target.key) return null;
  return (
    devices
      .find((each) => each.id === target.device && each.type === 'HomeAssistant')
      ?.commands.map(commandOf)
      .find((each) => isRecord(each.ha) && each.ha.key === target.key) ?? null
  );
}

/** A Home Assistant command's control, or `unknown` for one this app does not know; none for another command. */
export function haKind(
  device: Device,
  command: DeviceCommand,
  devices: readonly Device[],
): HaKind | 'unknown' | null {
  const own = haCommand(device, command, devices);
  if (!own) return null;
  // A command without a kind is a press, as the Hub sends it.
  if (own.kind === undefined) return 'button';
  return (HA_KINDS as readonly string[]).includes(own.kind) ? (own.kind as HaKind) : 'unknown';
}

/**
 * Why a tap does not send a command, or null when it does (docs/API.md 12.2, 12.4): a slider or
 * a select takes a value, which only a remote key or an activity step carries (the Hub refuses a
 * send without one, 400 "value required"); a control this app does not know is never sent.
 */
export function unsentReason(
  device: Device,
  command: DeviceCommand,
  devices: readonly Device[],
): MessageKey | null {
  const kind = haKind(device, command, devices);
  if (kind === 'slider' || kind === 'select') return 'devices.ha_needs_value';
  return kind === 'unknown' ? 'devices.ha_unknown_kind' : null;
}

/** A command's title: a Home Assistant command's label, else its name. */
export function commandTitle(
  device: Device,
  command: DeviceCommand,
  devices: readonly Device[],
): string {
  return haCommand(device, command, devices)?.label || command.name;
}

const HA_KIND_LABELS: Readonly<Record<HaKind, MessageKey>> = {
  button: 'devices.ha_kind_button',
  switch: 'devices.ha_kind_switch',
  slider: 'devices.ha_kind_slider',
  select: 'devices.ha_kind_select',
};

/** Under a Home Assistant command: its control when the catalog gives one, and why a tap does not send it. */
export function haDetails(
  device: Device,
  command: DeviceCommand,
  devices: readonly Device[],
): string[] {
  const kind = haKind(device, command, devices);
  // A command the catalog gave no kind is a press: nothing to say.
  if (!kind || haCommand(device, command, devices)?.kind === undefined) return [];
  const reason = unsentReason(device, command, devices);
  return [...(kind === 'unknown' ? [] : [t(HA_KIND_LABELS[kind])]), ...(reason ? [t(reason)] : [])];
}

/** A device's commands, each with its place on the device. */
export function deviceCommands(device: Device): CommandMatch[] {
  return device.commands.map((command, slot) => ({ device, command: commandOf(command), slot }));
}

/**
 * A remote's page of a device lists its first 255 commands (rf_config_push.c), or the buttons
 * chosen for it, 255 too. The Hub itself keeps more, and sends them by name.
 */
export const REMOTE_COMMANDS_MAX = 255;

/** Whether a remote's page of the device leaves commands out; one hidden on the remote has no page. */
export function overRemoteLimit(device: Device): boolean {
  return device.commands.length > REMOTE_COMMANDS_MAX && device.hideOnRemote !== true;
}

/** The Devices tab leaves out the devices set to "Hide in Devices" (docs/API.md 3.2). */
export function shownDevices(devices: readonly Device[]): Device[] {
  return devices.filter((device) => device.hideInDevicesTab !== true);
}

/** The devices `shownDevices` leaves out: those of the "Hidden devices" page. */
export function hiddenDevices(devices: readonly Device[]): Device[] {
  return devices.filter((device) => device.hideInDevicesTab === true);
}

/**
 * The full Hub order with the shown device at `index` moved one shown place up (-1) or down
 * (+1), as the ids `/api/devices-reorder` takes. The moved device is put beside its shown
 * neighbour in the full order — before it when moving up, after it when moving down — so a
 * hidden device between the two never leaves the move invisible. Null when there is no shown
 * neighbour that way, or the shown device is not in the full order.
 */
export function movedDeviceOrder(
  all: readonly Device[],
  shown: readonly Device[],
  index: number,
  delta: -1 | 1,
): string[] | null {
  const moved = shown[index];
  const neighbour = shown[index + delta];
  if (!moved || !neighbour) return null;
  const order = all.map((device) => device.id);
  const from = order.indexOf(moved.id);
  const at = order.indexOf(neighbour.id);
  if (from < 0 || at < 0) return null;
  order.splice(from, 1);
  // Removing the moved device shifts its neighbour by one when it sat above it.
  const target = (from < at ? at - 1 : at) + (delta === 1 ? 1 : 0);
  order.splice(target, 0, moved.id);
  return order;
}

/**
 * The devices a device page offers to switch to (legacy `#manageDeviceSelect`): those of the
 * Devices tab, and the one shown even when it is hidden there, in the Hub's order.
 */
export function switchableDevices(devices: readonly Device[], current: Device): Device[] {
  return devices.filter((device) => device === current || device.hideInDevicesTab !== true);
}

/** "IR · Example · Panel-1": how the device is controlled, its maker and its model. */
export function deviceProperties(device: Device): string {
  return [transportBadge(device), device.manufacturer, device.model].filter(Boolean).join(' · ');
}

export interface PowerState {
  readonly label: string;
  /** The status dot's tone: amber when the source cannot see the device (UI_DESIGN.md 9). */
  readonly tone: StatusTone;
}

/**
 * A device's state as the screens show it. While the Hub is not connected its last states may be
 * out of date, so the device shows as unknown (docs/UI_DESIGN.md 9), not as it last was.
 */
export function shownState(
  hub: Pick<HubStore, 'connection' | 'deviceStates'>,
  deviceId: string,
): DeviceStateEntry | undefined {
  const state = hub.deviceStates[deviceId];
  return state && hub.connection !== 'connected' ? { ...state, available: false } : state;
}

/**
 * How far open a cover is, 0 to 1, or null. A cover has no power state: its source reports
 * `power` unknown and its position in `level` (docs/API.md 13.4).
 */
function coverPosition(
  state: DeviceStateEntry | undefined,
  device: Pick<Device, 'group'> | undefined,
): number | null {
  if (device?.group !== 'cover' || state?.available !== true || state.power !== 'unknown')
    return null;
  const { level } = state;
  return typeof level === 'number' && level >= 0 && level <= 1 ? level : null;
}

/**
 * The power state of docs/UI_DESIGN.md section 9: none without a source (no entry), "State
 * unknown" when the source cannot see the device, "Off" only when a source says off. A cover
 * (`device`) that reports its position is "Open" or "Closed" instead.
 */
export function powerState(
  state: DeviceStateEntry | undefined,
  device?: Pick<Device, 'group'>,
): PowerState | null {
  if (state === undefined) return null;
  const position = coverPosition(state, device);
  if (position !== null) {
    return position > 0
      ? { label: t('devices.state_open'), tone: 'live' }
      : { label: t('devices.state_closed'), tone: 'inactive' };
  }
  if (!state.available || state.power === 'unknown') {
    return { label: t('devices.state_unknown'), tone: 'attention' };
  }
  return state.power === 'on'
    ? { label: t('devices.state_on'), tone: 'live' }
    : { label: t('devices.state_off'), tone: 'inactive' };
}

const PLAYING: Readonly<Record<NonNullable<DeviceStateEntry['playing']>, MessageKey>> = {
  playing: 'devices.state_playing',
  paused: 'devices.state_paused',
  idle: 'devices.state_idle',
};

/**
 * What the source reports of a device that is on: its input in lists, then on the device page
 * the volume, mute, playback and app (`full`). Of a cover (`device`) partly open, how far.
 */
export function stateDetails(
  state: DeviceStateEntry | undefined,
  full = false,
  device?: Pick<Device, 'group'>,
): string[] {
  const position = coverPosition(state, device);
  if (position !== null && position > 0 && position < 1) {
    // Never 0% or 100%: those are "Closed" and "Open".
    const percent = Math.min(99, Math.max(1, Math.round(position * 100)));
    return [formatNumber(percent / 100, { style: 'percent' })];
  }
  if (state?.available !== true || state.power !== 'on') return [];
  const details = state.input ? [state.input] : [];
  if (!full) return details;
  if (typeof state.volume === 'number' && Number.isFinite(state.volume)) {
    details.push(
      t('devices.state_volume', { volume: formatNumber(Math.round(state.volume * 100)) }),
    );
  }
  if (state.muted === true) details.push(t('devices.state_muted'));
  // A playback state this app does not know yet is left out, not shown as a key.
  if (state.playing && Object.hasOwn(PLAYING, state.playing))
    details.push(t(PLAYING[state.playing]));
  if (state.app) details.push(state.app);
  return details;
}

/** "On · HDMI 1 · Example Panel-1 · 2 commands": the state first, when there is one. */
export function deviceSubtitle(device: Device, state: DeviceStateEntry | undefined): string {
  const model = [device.manufacturer, device.model].filter(Boolean).join(' ');
  return [
    powerState(state, device)?.label,
    ...stateDetails(state, false, device),
    model,
    t('counts.commands', { count: device.commands.length }),
  ]
    .filter(Boolean)
    .join(' · ');
}

/** Case and accents ignored: "recepteur" finds "Récepteur". */
function fold(text: string): string {
  return text.normalize('NFD').replace(/\p{M}/gu, '').toLowerCase();
}

/** A filter for the search field's text; every text matches an empty query. */
export function matcher(query: string): (text: string | undefined) => boolean {
  const folded = fold(query.trim());
  return (text) => folded === '' || (text !== undefined && fold(text).includes(folded));
}

/**
 * A command's key in a list: its device and its place there. Names repeat (two commands of one
 * name, a combined device's transports) and ids are not on every command (docs/API.md 3.10).
 */
export function commandKey({ device, slot }: CommandMatch): string {
  return `${device.id}:${slot}`;
}

export interface CommandMatch {
  readonly device: Device;
  readonly command: DeviceCommand;
  /** Its index in the device's `commands`. */
  readonly slot: number;
}

/**
 * Whether a command matches a search: by its name, or by the title it is shown with (a Home
 * Assistant command's label, `commandTitle`, found through `all` for a Combined device's `ha`
 * command).
 */
export function commandMatches(
  matches: (text: string | undefined) => boolean,
  device: Device,
  command: DeviceCommand,
  all: readonly Device[],
): boolean {
  return matches(command.name) || matches(commandTitle(device, command, all));
}

/**
 * The devices whose name, maker or model match, and every matching command of the devices. An
 * empty search lists every device and no command. `all` is every device of the Hub, for the label
 * of a Combined device's `ha` command.
 */
export function searchDevices(
  devices: readonly Device[],
  query: string,
  all: readonly Device[] = devices,
): { devices: Device[]; commands: CommandMatch[] } {
  const matches = matcher(query);
  return {
    devices: devices.filter(
      (device) => matches(device.name) || matches(device.manufacturer) || matches(device.model),
    ),
    commands:
      query.trim() === ''
        ? []
        : devices.flatMap((device) =>
            deviceCommands(device).filter(({ command }) =>
              commandMatches(matches, device, command, all),
            ),
          ),
  };
}
