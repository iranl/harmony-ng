import type { HubHttpClient } from './http';
import type { Device, DeviceCommand, Inventory } from './types';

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

/** A command as a client sends it: the legacy client still accepts bare names (docs/API.md 3.1). */
export function commandOf(command: DeviceCommand | string): DeviceCommand {
  return typeof command === 'string' ? { name: command } : command;
}

/**
 * Sends one command of a device at once, outside any activity (docs/API.md 5.1). `live` marks a
 * person's press: the Hub sends it like a remote key, without the gaps an automation waits for.
 * A combined device can hold one name on several transports (3.10): a command that names its
 * transport also gives its stable id, its transport and its plugin, which pick the one tapped.
 */
export function sendDeviceCommand(
  http: Pick<HubHttpClient, 'post'>,
  deviceId: string,
  command: DeviceCommand,
): Promise<unknown> {
  const { name, id, transport, plugin } = command;
  const slot =
    typeof transport === 'string' && transport !== ''
      ? {
          ...(id !== undefined && { commandId: String(id) }),
          transport,
          ...(typeof plugin === 'string' && plugin !== '' && { plugin }),
        }
      : {};
  return http.post('/api/ir-send', { deviceId, command: name, ...slot, live: true });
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
