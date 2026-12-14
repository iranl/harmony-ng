import type { MessageKey } from '../../lib/i18n/index.svelte';
import type { CommandFields } from '../../lib/services/commands';
import {
  combinedTransport,
  deviceTransports,
  type CodePress,
  type DeviceTransport,
} from '../../lib/services/devices';
import type { CommandClass, Device, DeviceCommand } from '../../lib/services/types';
import { holdClassOf } from './devices';

/** How an infrared code is written: raw timings, or a Harmony keycode (`G:<protocol>:…`). */
export type IrProtocol = 'raw' | 'keycode';

/** The legacy editor's bounds; the Hub stores up to 20 and sends a press by `pressMinRepeats`. */
export const COMMAND_REPEATS = { min: 1, max: 10, hubDefault: 3 } as const;

/** A command's own port mask (docs/API.md 3.5): 0 sends it on the device's port. */
export const COMMAND_PORTS = [0, 7, 1, 2, 4, 3, 5, 6] as const;

/** The commands the Hub adds to a Bluetooth device for its link: kept, as the legacy list keeps them. */
const LOCKED_NAMES: readonly string[] = ['Connect', 'Disconnect'];

/** The transports whose code the editor shows: the others' are made by their own creators. */
const CODE_TRANSPORTS = ['ir', 'bluetooth', 'plugin'] as const;
export type CodeTransport = (typeof CODE_TRANSPORTS)[number];

export interface CommandForm {
  name: string;
  protocol: IrProtocol;
  code: string;
  repeats: number;
  port: number;
  commandClass: CommandClass;
}

/**
 * The transport a command goes over: on a combined device its own, or the device's first for
 * one that names none or one the app does not know (docs/API.md 3.10).
 */
export function commandTransport(device: Device, command: DeviceCommand): DeviceTransport {
  const own =
    device.type === 'Combined' && typeof command.transport === 'string'
      ? combinedTransport(command.transport)
      : undefined;
  return own ?? deviceTransports(device)[0];
}

/** Connect and Disconnect of a Bluetooth link cannot be deleted (legacy `renderStudioCommandsList`). */
export function isLockedCommand(device: Device, command: DeviceCommand): boolean {
  return LOCKED_NAMES.includes(command.name) && commandTransport(device, command) === 'bluetooth';
}

/** The Hub refuses to change a Home Assistant device's commands: they come from its catalog (12.3). */
export function commandsEditable(device: Device): boolean {
  return device.type !== 'HomeAssistant';
}

/** Whether the editor shows the command's code. */
export function editsCode(transport: DeviceTransport): transport is CodeTransport {
  return (CODE_TRANSPORTS as readonly DeviceTransport[]).includes(transport);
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

/** A command as the editor opens it. */
export function commandForm(command: DeviceCommand): CommandForm {
  const code = command.raw || command.keyCode || '';
  const port = Number(command.port);
  return {
    name: command.name,
    protocol: irProtocol(code) ?? 'raw',
    code,
    repeats: Math.min(COMMAND_REPEATS.max, Number(command.repeats) || COMMAND_REPEATS.hubDefault),
    port: (COMMAND_PORTS as readonly number[]).includes(port) ? port : 0,
    commandClass: holdClassOf(command),
  };
}

/** Why the form cannot be saved yet; null when it can. */
export function commandProblem(transport: DeviceTransport, form: CommandForm): MessageKey | null {
  if (form.name.trim() === '') return 'commands.name_required';
  if (!editsCode(transport)) return null;
  const code = cleanCode(form.code);
  if (code === '') return 'commands.code_required';
  // A code of another kind would also move a combined device's command to another transport.
  if (transport === 'ir' && irProtocol(code) !== form.protocol) {
    return form.protocol === 'keycode' ? 'commands.code_not_keycode' : 'commands.code_not_raw';
  }
  return null;
}

/** What a save sends: the fields of the command's transport only (docs/API.md 3.5). */
export function commandFields(transport: DeviceTransport, form: CommandForm): CommandFields {
  return {
    name: form.name.trim(),
    ...(editsCode(transport) && { raw: cleanCode(form.code) }),
    ...(transport === 'ir' && { repeats: form.repeats, port: form.port }),
    // The Hub keeps only the name of a command that points at Home Assistant (12.3).
    ...(transport !== 'ha' && { commandClass: form.commandClass }),
  };
}

/**
 * How Test sends the code typed: as a tap of the saved command would, on the command's port,
 * else the device's (7 when it has none), with the device's press repeats (docs/API.md 5.1).
 */
export function testPress(device: Device, form: CommandForm): CodePress {
  return {
    port: form.port || Number(device.controlPort) || 7,
    ...(typeof device.pressMinRepeats === 'number' && { repeats: device.pressMinRepeats }),
  };
}
