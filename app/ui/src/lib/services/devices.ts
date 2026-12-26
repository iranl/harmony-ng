import { isRecord } from '../util/guards';
import { HubError, type HubHttpClient } from './http';
import type {
  ActivityStep,
  Device,
  DeviceCommand,
  DeviceInput,
  DeviceUser,
  Inventory,
  NetConnectionSave,
  StateProbe,
  StateSource,
} from './types';

/** docs/API.md 3.1: every device and its commands, as `devices.json` stores them. */
export function getInventory(http: Pick<HubHttpClient, 'get'>): Promise<Inventory> {
  return http.get<Inventory>('/api/inventory');
}

/**
 * The first device of each id, as the Hub keeps them (docs/API.md 13.1): it sends to the first
 * one, so an imported list that repeats an id shows the device the Hub reaches.
 */
export function firstOfEachId(devices: readonly Device[]): Device[] {
  const seen = new Set<string>();
  return devices.filter((device) => !seen.has(device.id) && seen.add(device.id));
}

/**
 * The settings a device save changes (docs/API.md 3.2, 3.10, 13): a field left out keeps what the
 * Hub stored. `pressMinRepeats` `''` and `stateSource` / `stateProbe` `null` remove the value. An
 * HTTP or TCP device's connection is among its fields (3.9).
 */
export interface DeviceChanges extends NetConnectionSave {
  name?: string;
  manufacturer?: string;
  model?: string;
  icon?: string;
  /** Only `Combined`: a device of one transport becomes a combined one (3.10). */
  type?: 'Combined';
  transports?: string[];
  plugin?: string;
  plugins?: Record<string, Record<string, unknown>>;
  config?: Record<string, unknown>;
  controlPort?: number;
  interDeviceDelay?: number;
  interKeyDelay?: number;
  holdInterKeyDelay?: number;
  pressMinRepeats?: number | '';
  repeatPerHold?: boolean;
  powerOnDelay?: number;
  isPowerAlwaysOn?: boolean;
  powerOnSequence?: ActivityStep[];
  powerOffSequence?: ActivityStep[];
  hideOnRemote?: boolean;
  hideInDevicesTab?: boolean;
  btAutoReconnect?: 0 | 1;
  btReconnectDurationSec?: number;
  btReconnectDelaySec?: number;
  btTriggerDeviceId?: string;
  btTriggerCommandName?: string;
  /** null removes the stored value, so the Hub's default applies again (docs/API.md 3.2). */
  btVendorId?: number | null;
  btProductId?: number | null;
  btName?: string | null;
  stateSource?: StateSource | null;
  stateProbe?: StateProbe | null;
  /** The whole list, which replaces the stored one; `[]` removes it (3.2). */
  inputs?: DeviceInput[];
  /** A combined device's HTTP and TCP connections (3.10); another's are its own fields. */
  http?: NetConnectionSave;
  tcp?: NetConnectionSave;
}

/** Saves settings of a device the Hub has (docs/API.md 3.2). */
export async function saveDevice(
  http: Pick<HubHttpClient, 'post'>,
  deviceId: string,
  changes: DeviceChanges,
): Promise<void> {
  const reply = await http.post<{ ok?: boolean } | undefined>('/api/device-save', {
    deviceId,
    ...changes,
  });
  if (reply?.ok === false) {
    throw new HubError('http', 'The Hub did not save the device', { status: 200, data: reply });
  }
}

/**
 * Deletes a device nothing uses (docs/API.md 3.3). The Hub answers `200 {"ok": false}` for an id
 * it does not have, which is no success either; a device still in use is refused with `409` and
 * what uses it (`deviceUsersOf`).
 */
export async function deleteDevice(
  http: Pick<HubHttpClient, 'post'>,
  deviceId: string,
): Promise<void> {
  const reply = await http.post<{ ok?: boolean } | undefined>('/api/device-delete', { deviceId });
  if (reply?.ok !== true) {
    throw new HubError('http', 'The Hub has no such device', { status: 200, data: reply });
  }
}

/**
 * Stores the order of every device (docs/API.md 3.2, `/api/devices-reorder`): `ids` is the
 * complete list of the Hub's devices, in the new order, hidden ones included. The Hub refuses
 * with 400 when the id set no longer matches what it has, which `http.post` raises; an answer
 * that says it did not store the order is no success either.
 */
export async function reorderDevices(
  http: Pick<HubHttpClient, 'post'>,
  ids: readonly string[],
): Promise<void> {
  const reply = await http.post<{ ok?: boolean } | undefined>('/api/devices-reorder', {
    order: [...ids],
  });
  if (reply?.ok === false) {
    throw new HubError('http', 'The Hub did not store the device order', {
      status: 200,
      data: reply,
    });
  }
}

/** What uses a device whose delete the Hub refused, or null for any other failure. */
export function deviceUsersOf(error: unknown): DeviceUser[] | null {
  if (!(error instanceof HubError) || error.status !== 409 || !isRecord(error.data)) return null;
  const { users } = error.data;
  return Array.isArray(users) ? (users as DeviceUser[]) : null;
}

export type PowerAction = 'on' | 'off' | 'toggle';

/**
 * The command names each power action looks for, case ignored: the names the Hub itself treats
 * as power commands (payload/source/orchestrator_queue.c).
 */
export const POWER_NAMES: Readonly<Record<PowerAction, readonly string[]>> = {
  on: ['poweron'],
  off: ['poweroff'],
  toggle: ['powertoggle', 'power'],
};

/** A command as a client sends it: the legacy client still accepts bare names (docs/API.md 3.1). */
export function commandOf(command: DeviceCommand | string): DeviceCommand {
  return typeof command === 'string' ? { name: command } : command;
}

/** The power actions a device has: its discrete PowerOn and PowerOff, and its toggle. */
export function powerCommands(device: Device): Partial<Record<PowerAction, DeviceCommand>> {
  const commands = device.commands.map(commandOf);
  const found: Partial<Record<PowerAction, DeviceCommand>> = {};
  for (const [action, names] of Object.entries(POWER_NAMES) as [PowerAction, string[]][]) {
    const command = commands.find(({ name }) => names.includes(name.toLowerCase()));
    if (command) found[action] = command;
  }
  return found;
}

/**
 * What picks one command among same-named ones of a device (docs/API.md 3.5, 3.10): its stable
 * id, its transport and its plugin, each when it has one.
 */
export function commandSlot({ id, transport, plugin }: DeviceCommand): {
  commandId?: string;
  transport?: string;
  plugin?: string;
} {
  return {
    ...(id !== undefined && { commandId: String(id) }),
    ...(typeof transport === 'string' && transport !== '' && { transport }),
    ...(typeof plugin === 'string' && plugin !== '' && { plugin }),
  };
}

/**
 * Which of a device's commands a binding names: by its stable id, else by its name, transport and
 * plugin, else by its name and transport, else by its name (the first of that name), else by those
 * without letter case, as the Hub compares names (device_cmd_find.h); -1 when none matches.
 */
export function commandIndex(
  commands: readonly DeviceCommand[],
  {
    command,
    commandId,
    transport,
    plugin,
  }: { command?: string; commandId?: string; transport?: string; plugin?: string },
): number {
  const exact = (each: DeviceCommand) => each.name === command;
  const folded = (each: DeviceCommand) => each.name.toLowerCase() === command?.toLowerCase();
  const inTransport = (named: typeof exact, each: DeviceCommand) =>
    Boolean(transport) && named(each) && each.transport === transport;
  const tries = [
    (each: DeviceCommand) => commandId !== undefined && String(each.id) === commandId,
    ...[exact, folded].flatMap((named) => [
      (each: DeviceCommand) =>
        Boolean(plugin) && inTransport(named, each) && each.plugin === plugin,
      (each: DeviceCommand) => inTransport(named, each),
      named,
    ]),
  ];
  for (const matches of tries) {
    const index = commands.findIndex(matches);
    if (index >= 0) return index;
  }
  return -1;
}

/** The wait for a send without `live`: the gaps before its answer can add up past 12 s. */
const QUEUED_SEND_TIMEOUT_MS = 30000;

/**
 * A key's part in a send (docs/API.md 5.1): `tap` is one whole keystroke; a held key sends
 * `press`, then `hold` while it stays down, then `release`, and the Hub repeats it natively.
 */
export type KeyAction = 'tap' | 'press' | 'hold' | 'release';

/**
 * Sends one command of a device at once, outside any activity (docs/API.md 5.1). By default it
 * is a person's press (`live`): the Hub sends it like a remote key, without the gaps an
 * automation waits for. A combined device can hold one name on several transports (3.10): a
 * command that names its transport also gives its stable id, its transport and its plugin, which
 * pick the one tapped.
 *
 * `live: false` is for a program sending a list (the IR lab): its commands wait the device's
 * gaps, and the Hub never drops one that waited in the queue, as it drops a stale live key. The
 * Hub then refuses a name several commands share (409) where a live key takes the first, so the
 * command always gives what picks it. The Hub answers only after the gaps before it, each up to
 * 10 s (the send it waits behind can carry its own), so it gets a longer wait than the default
 * 12 s. For an HTTP or TCP device the answer means queued, not sent.
 *
 * A person's key sends its `action`, a tap by default.
 */
export function sendDeviceCommand(
  http: Pick<HubHttpClient, 'post'>,
  deviceId: string,
  command: DeviceCommand,
  {
    live = true,
    action = 'tap',
    value,
  }: {
    live?: boolean;
    action?: KeyAction;
    /** A fixed value the command takes (docs/API.md 5.1, 12.4). */
    value?: number | string;
  } = {},
): Promise<unknown> {
  const named = typeof command.transport === 'string' && command.transport !== '';
  const slot = named || !live ? commandSlot(command) : {};
  const body = { deviceId, command: command.name, ...slot, ...(value !== undefined && { value }) };
  if (!live) return http.post('/api/ir-send', body, { timeoutMs: QUEUED_SEND_TIMEOUT_MS });
  // A tap is the route's default: its body stays as it was.
  const key = { ...body, ...(action !== 'tap' && { action }), live: true };
  // A release outlives the page: a Bluetooth key stays down until it reaches the Hub.
  return action === 'release'
    ? http.post('/api/ir-send', key, { keepalive: true })
    : http.post('/api/ir-send', key);
}

/** How a code sent as it is goes out (docs/API.md 5.1, "Request by Raw Pronto"). */
export interface CodePress {
  /** The IR port mask: 1 the Hub, 2 and 4 the blasters, 7 all. */
  readonly port: number;
  /** N of the press; left out, the Hub sends 3. */
  readonly repeats?: number;
}

/**
 * Sends an infrared code that no command holds yet (Pronto hex, learned timings or a `G:`
 * keycode), to try it before it is saved.
 */
export function sendIrCode(
  http: Pick<HubHttpClient, 'post'>,
  code: string,
  { port, repeats }: CodePress,
): Promise<unknown> {
  return http.post('/api/ir-send', {
    pronto: code,
    port,
    ...(repeats !== undefined && { repeats }),
  });
}

/** How the Hub reaches a device: the badge of docs/UI_DESIGN.md 7.5. */
export type DeviceTransport = 'ir' | 'bluetooth' | 'network' | 'mqtt' | 'plugin' | 'ha';

/** The transports a Combined device lists (docs/API.md 3.10), by badge. */
const COMBINED_TRANSPORTS: Readonly<Record<string, DeviceTransport>> = {
  ir: 'ir',
  bt: 'bluetooth',
  http: 'network',
  tcp: 'network',
  mqtt: 'mqtt',
  plugin: 'plugin',
  ha: 'ha',
};

/** The badge of a transport a Combined device or its command names; undefined for another. */
export function combinedTransport(name: string): DeviceTransport | undefined {
  return Object.hasOwn(COMBINED_TRANSPORTS, name) ? COMBINED_TRANSPORTS[name] : undefined;
}

/**
 * The transports of a device, primary first, each once. The kind follows `type` as the Hub reads
 * it (docs/API.md 3.1, 3.9, 3.10, 12.3): a `bdaddr` alone does not make a device Bluetooth, since
 * a device of another kind linked to a host has one too.
 */
export function deviceTransports(device: Device): DeviceTransport[] {
  const type = device.type ?? '';
  if (type === 'HomeAssistant') return ['ha'];
  if (type === 'Combined') {
    const listed = (device.transports ?? []).flatMap((name) => combinedTransport(name) ?? []);
    return listed.length > 0 ? [...new Set(listed)] : ['ir'];
  }
  if ((typeof device.plugin === 'string' && device.plugin) || type.startsWith('plugin:')) {
    return ['plugin'];
  }
  if (type === 'HTTP' || type === 'TCP') return ['network'];
  if (type === 'MQTT' || device.mqttEnabled === true) return ['mqtt'];
  if (type === 'BT' || type === 'BTHID' || type.includes('Bluetooth')) return ['bluetooth'];
  return ['ir'];
}

/**
 * A device the Hub does not have yet, as `POST /api/device-save` takes it (docs/API.md 3.2, 3.9,
 * 3.10): no id, so the Hub gives it the lowest free one.
 */
export interface NewDevice {
  name: string;
  type: string;
  manufacturer: string;
  model: string;
  icon: string;
  controlPort?: number;
  transports?: string[];
  plugin?: string;
  config?: Record<string, unknown>;
  plugins?: Record<string, Record<string, unknown>>;
  http?: Record<string, unknown>;
  tcp?: Record<string, unknown>;
  mqttEnabled?: boolean;
  mqttTopic?: string;
  mqttPulseMs?: number;
  btVendorId?: number;
  btProductId?: number;
  btName?: string;
  commands?: DeviceCommand[];
}

/** Creates a device in one write, its commands included; resolves with the id the Hub gave it. */
export async function createDevice(
  http: Pick<HubHttpClient, 'post'>,
  device: NewDevice,
): Promise<string> {
  const reply = await http.post<{ deviceId?: string | number; id?: string | number }>(
    '/api/device-save',
    device,
  );
  return String(reply.deviceId ?? reply.id ?? '');
}

/**
 * Whether the Hub would cut the device name: it keeps 255 bytes (payload/source/config_sanitize.c,
 * `clean_display_name`), even inside a character.
 */
export const deviceNameTooLong = (name: string) => new TextEncoder().encode(name).length > 255;

/**
 * A device name as the Hub stores it (`clean_display_name`): without "<", ">" and control
 * characters, "Device" when nothing is left. The name fits: see `deviceNameTooLong`.
 */
export function storedName(name: string): string {
  return [...name].filter((char) => !'<>\u007f'.includes(char) && char >= ' ').join('') || 'Device';
}

/**
 * The MQTT topic of a new device's commands (docs/API.md 8.1): one topic level from its name,
 * letters and digits of any script kept and "_" for the rest ("Den / AVR" is den_avr), "device"
 * when nothing is left.
 */
export function mqttButtonTopic(name: string): string {
  const slug =
    name
      .toLowerCase()
      .replace(/[^\p{L}\p{N}_-]+/gu, '_')
      .replace(/^_+|_+$/g, '') || 'device';
  return `{base_topic}/button/${slug}/{command}`;
}
