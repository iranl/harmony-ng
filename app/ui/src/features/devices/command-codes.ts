import type { DeviceTransport } from '../../lib/services/devices';
import type { DeviceCommand } from '../../lib/services/types';

/** How an infrared code is written: raw timings, or a Harmony keycode (`G:<protocol>:…`). */
export type IrProtocol = 'raw' | 'keycode';

/** A command's code as the Hub stores it. */
export function commandCode(command: DeviceCommand): string {
  return command.raw || command.keyCode || '';
}

/** A code as the Hub reads it: one space between words, so a Pronto pasted over lines is kept. */
export function cleanCode(code: string): string {
  return code.trim().replace(/\s+/g, ' ');
}

/**
 * How an infrared code is written, by the rules the Hub uses to tell one (http_api_commands.c,
 * `code_is_ir`); undefined for a code that is not infrared.
 */
export function irProtocol(code: string): IrProtocol | undefined {
  if (code.startsWith('G:')) return /^G:(MQTT|HID)/i.test(code) ? undefined : 'keycode';
  // Learned timings: F<carrier>, then marks P<µs> and spaces S<µs>, at least one of each.
  if (/^f/i.test(code)) {
    return /^F[0-9a-f]+(?:[PS][0-9a-f]+)+$/i.test(code) && /P/i.test(code) && /S/i.test(code)
      ? 'raw'
      : undefined;
  }
  // Pronto hex: six or more words of four hex digits.
  return /^[0-9a-f]{4}(?: [0-9a-f]{4}){5,}$/i.test(code) ? 'raw' : undefined;
}

/**
 * The plugin a code names: `PLUGIN:<id>:<action>`, or `PLUGIN:<id>` alone, with an id the Hub
 * takes (net_device.h, `net_parse_plugin_keycode` and `net_safe_plugin_id`).
 */
export function codePlugin(code: string): string | undefined {
  return /^PLUGIN:([A-Za-z0-9_-]{1,63})(?::|$)/i.exec(code)?.[1];
}

/** A Bluetooth key, macro or PS3 remote key (http_api_commands.c, `code_transport`). */
const BLUETOOTH_CODE = /^(?:HID:|G:HID|PS3:)/i;

/**
 * The transport a code plainly belongs to, by the Hub's `code_transport`; undefined when the code
 * alone cannot tell (a plugin action written without its prefix, a broadcast, a typo).
 */
export function codeTransport(code: string): DeviceTransport | undefined {
  if (/^PLUGIN:/i.test(code)) return 'plugin';
  if (code.startsWith('G:MQTT')) return 'mqtt';
  if (BLUETOOTH_CODE.test(code) || code.startsWith('BT:SCRIPT:')) return 'bluetooth';
  if (code.startsWith('HTTP:') || code.startsWith('TCP:')) return 'network';
  return irProtocol(code) && 'ir';
}

/** The link commands of a Bluetooth host, which the Hub sends over Bluetooth by name. */
export const LINK_NAMES: readonly string[] = [
  'connect',
  'disconnect',
  'bt_connect',
  'bt_disconnect',
];

/**
 * Whether the Hub sends a code over Bluetooth on a device that is not Combined, whatever the
 * device's type: an IR TV linked to a host sends its keyboard keys, PS3 keys and broadcasts that
 * way (hw_action.c, `hw_execute_command`).
 */
export function bluetoothCode(code: string): boolean {
  return BLUETOOTH_CODE.test(code) || unansweredCode(code);
}

/** A broadcast or a script, sent over Bluetooth without an answer from a host. */
export function unansweredCode(code: string): boolean {
  return code.startsWith('BLEADV:') || code.startsWith('BT:SCRIPT:');
}

/** Whether a command of a device that is not Combined goes over Bluetooth, by its code or name. */
export function sentOverBluetooth(command: DeviceCommand): boolean {
  return bluetoothCode(commandCode(command)) || LINK_NAMES.includes(command.name.toLowerCase());
}
