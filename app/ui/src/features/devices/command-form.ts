import type { MessageKey } from '../../lib/i18n/index.svelte';
import type { CommandFields } from '../../lib/services/commands';
import { commandSlot, type CodePress, type DeviceTransport } from '../../lib/services/devices';
import type { NetTransport } from '../../lib/services/net-devices';
import type { CommandClass, Device, DeviceCommand } from '../../lib/services/types';
import {
  HTTP_METHODS,
  headerLines,
  netCommandFields,
  netCommandProblems,
  netPath,
  parseHeaders,
  type NetCommandForm,
  type NetProblem,
} from './add/net';
import {
  bluetoothCode,
  cleanCode,
  codePlugin,
  codeTransport,
  commandCode,
  irProtocol,
  type IrProtocol,
} from './command-codes';
import {
  commandNetTransport,
  commandPlugin,
  commandTransport,
  devicePlugins,
  holdClassOf,
  isLockedCommand,
} from './devices';
import { CONTROL_PORTS, IR_PORTS_ALL, IR_PORT_REMOTE } from './settings/device-form';
import { btScriptOfCode } from './tools/bt-macro.svelte';

/**
 * The Hub's bounds (docs/API.md 3.5): the legacy editor stops at 10 but keeps a higher value, so
 * a save must not lower one either. A press is sent by the device's `pressMinRepeats`.
 */
export const COMMAND_REPEATS = { min: 1, max: 20, hubDefault: 3 } as const;

/** A command's own port mask (docs/API.md 3.5): the device's list, where 0 sends it on the device's port. */
export const COMMAND_PORTS = CONTROL_PORTS;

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
  icon: string;
  httpMethod: (typeof HTTP_METHODS)[number];
  httpPath: string;
  httpBody: string;
  httpContentType: string;
  httpHeaders: string;
  tcpPayload: string;
  tcpFormat: 'text' | 'hex';
}

function normalizeHttpMethod(method: string | undefined): (typeof HTTP_METHODS)[number] {
  const upper = method?.toUpperCase() as (typeof HTTP_METHODS)[number] | undefined;
  return upper && HTTP_METHODS.includes(upper) ? upper : 'GET';
}

/** Whether the editor shows the command's code. */
export function editsCode(transport: DeviceTransport): transport is CodeTransport {
  return (CODE_TRANSPORTS as readonly DeviceTransport[]).includes(transport);
}

/** A command as the editor opens it. */
export function commandForm(command: DeviceCommand): CommandForm {
  const code = commandCode(command);
  const port = Number(command.port);
  return {
    name: command.name,
    protocol: irProtocol(code) ?? 'raw',
    code,
    repeats: Math.min(COMMAND_REPEATS.max, Number(command.repeats) || COMMAND_REPEATS.hubDefault),
    port: Number.isInteger(port) && port >= 0 && port <= (IR_PORTS_ALL | IR_PORT_REMOTE) ? port : 0,
    commandClass: holdClassOf(command),
    icon: command.icon ?? '',
    httpMethod: normalizeHttpMethod(command.httpMethod),
    httpPath: command.httpPath ?? '',
    httpBody: command.httpBody ?? '',
    httpContentType: command.httpContentType ?? '',
    httpHeaders: headerLines(command.httpHeaders),
    tcpPayload: command.tcpPayload ?? '',
    tcpFormat: command.tcpFormat === 'hex' ? 'hex' : 'text',
  };
}

/** The HTTP or TCP part of the form, as the creator of a new command holds it. */
function netForm(form: CommandForm): NetCommandForm {
  return {
    name: form.name,
    method: form.httpMethod,
    path: form.httpPath,
    body: form.httpBody,
    contentType: form.httpContentType,
    headers: form.httpHeaders,
    payload: form.tcpPayload,
    format: form.tcpFormat,
    commandClass: form.commandClass,
  };
}

/** Field-by-field HTTP/TCP validation problems; empty for non-network commands. */
export function netProblems(
  netTransport: NetTransport | null,
  form: CommandForm,
): Partial<Record<'path' | 'body' | 'contentType' | 'headers' | 'payload', NetProblem>> {
  return netTransport ? netCommandProblems(netTransport, netForm(form)) : {};
}

const NOT_OF_TRANSPORT: Readonly<Partial<Record<DeviceTransport, MessageKey>>> = {
  bluetooth: 'commands.code_not_bluetooth',
  plugin: 'commands.code_not_plugin',
};

/**
 * Why the code typed cannot go out as the command's; null when it can. It must be of the
 * command's kind, by the Hub's own rules.
 */
export function typedCodeProblem(transport: DeviceTransport, form: CommandForm): MessageKey | null {
  const code = cleanCode(form.code);
  if (!editsCode(transport)) return null;
  if (code === '') return 'commands.code_required';
  if (transport === 'ir') {
    if (irProtocol(code) === form.protocol) return null;
    return form.protocol === 'keycode' ? 'commands.code_not_keycode' : 'commands.code_not_raw';
  }
  // The Hub cannot read the plugin of such a code and would send it to the device's.
  if (transport === 'plugin' && /^PLUGIN:/i.test(code) && !codePlugin(code)) {
    return 'commands.code_plugin_id';
  }
  const plain = codeTransport(code);
  return plain && plain !== transport ? (NOT_OF_TRANSPORT[transport] ?? null) : null;
}

/**
 * Why Test cannot send the code typed, which goes out as infrared: where the Hub sends a command
 * by its code, a Bluetooth one is taken on save and goes out over Bluetooth only once saved.
 */
export function testProblem(
  transport: DeviceTransport,
  form: CommandForm,
  sendsByCode = false,
): MessageKey | null {
  if (sendsByCode && transport === 'ir' && bluetoothCode(cleanCode(form.code))) {
    return 'commands.test_after_save';
  }
  return typedCodeProblem(transport, form);
}

/**
 * Why the code cannot be saved; null when it can. A stored code is kept as it is, whatever it
 * holds: only a new one is checked. Where the Hub sends a command by its code (`sendsByCode`), a
 * new code of the other kind, infrared or Bluetooth, is taken: the command changes kind with it.
 */
export function codeProblem(
  transport: DeviceTransport,
  form: CommandForm,
  opened: CommandForm,
  sendsByCode = false,
): MessageKey | null {
  const code = cleanCode(form.code);
  if (code === cleanCode(opened.code)) return null;
  if (sendsByCode && (transport === 'ir' ? bluetoothCode(code) : irProtocol(code))) return null;
  return typedCodeProblem(transport, form);
}

/**
 * Whether the form holds a change to the command as it opened. The protocol alone is how the code
 * is read, not a change to it.
 */
export function formChanged(form: CommandForm, opened: CommandForm): boolean {
  return (
    form.name.trim() !== opened.name.trim() ||
    cleanCode(form.code) !== cleanCode(opened.code) ||
    form.repeats !== opened.repeats ||
    form.port !== opened.port ||
    form.commandClass !== opened.commandClass ||
    form.icon !== opened.icon ||
    form.httpMethod !== opened.httpMethod ||
    form.httpPath !== opened.httpPath ||
    form.httpBody !== opened.httpBody ||
    form.httpContentType !== opened.httpContentType ||
    form.httpHeaders !== opened.httpHeaders ||
    form.tcpPayload !== opened.tcpPayload ||
    form.tcpFormat !== opened.tcpFormat
  );
}

/**
 * The plugin a save sends for a plugin command: the one its new code names, else the one it
 * resolves to when it has no field of its own (a field goes with its slot). The Hub reads the code
 * sent, then the stored field, then the device's (http_api_commands.c, `cmd_resolve_plugin`).
 */
export function pluginToSend(
  device: Device,
  command: DeviceCommand,
  transport: DeviceTransport,
  form: CommandForm,
  opened: CommandForm,
): string | undefined {
  if (transport !== 'plugin') return undefined;
  const code = cleanCode(form.code);
  const named = code !== cleanCode(opened.code) ? codePlugin(code) : undefined;
  return named || (command.plugin ? undefined : commandPlugin(device, command) || undefined);
}

/**
 * Why a combined device cannot take the plugin a new code names: the Hub stores any id, compared
 * exactly, but sends only to the plugins the device has (its `plugins`, else its one `plugin`),
 * and to none on a device that has none (hw_action.c, `device_has_plugin_id`).
 */
export function missingPlugin(
  device: Device,
  transport: DeviceTransport,
  form: CommandForm,
  opened: CommandForm,
): MessageKey | null {
  const code = cleanCode(form.code);
  if (device.type !== 'Combined' || transport !== 'plugin' || code === cleanCode(opened.code)) {
    return null;
  }
  const named = codePlugin(code);
  return named && !devicePlugins(device).includes(named) ? 'commands.plugin_not_on_device' : null;
}

/** What a save sends: the fields of the command's transport only, the code when it changed. */
export function commandFields(
  transport: DeviceTransport,
  form: CommandForm,
  opened: CommandForm,
  netTransport: NetTransport | null = null,
): CommandFields {
  const code = cleanCode(form.code);
  const parsedHeaders = netTransport === 'http' ? parseHeaders(form.httpHeaders) : null;
  return {
    name: form.name.trim(),
    // Left out, the Hub keeps the stored code (http_api_commands.c).
    ...(editsCode(transport) && code !== cleanCode(opened.code) && { raw: code }),
    ...(transport === 'ir' && { repeats: form.repeats, port: form.port }),
    ...(netTransport === 'http' && {
      ...(form.httpMethod !== opened.httpMethod && { httpMethod: form.httpMethod }),
      ...(form.httpPath !== opened.httpPath && { httpPath: netPath(form.httpPath) }),
      ...(form.httpBody !== opened.httpBody && { httpBody: form.httpBody }),
      ...(form.httpContentType !== opened.httpContentType && {
        httpContentType: form.httpContentType.trim(),
      }),
      ...(form.httpHeaders !== opened.httpHeaders && {
        httpHeaders: parsedHeaders && 'headers' in parsedHeaders ? parsedHeaders.headers : [],
      }),
    }),
    ...(netTransport === 'tcp' && {
      ...(form.tcpPayload !== opened.tcpPayload && { tcpPayload: form.tcpPayload }),
      ...(form.tcpFormat !== opened.tcpFormat && { tcpFormat: form.tcpFormat }),
    }),
    // The Hub keeps only the name of a command that points at Home Assistant (12.3).
    ...(transport !== 'ha' && { commandClass: form.commandClass }),
    ...(form.icon !== opened.icon && { icon: form.icon || null }),
  };
}

/** Whether a new command can start from this one: its form shows everything a save must send. */
export function canDuplicate(device: Device, command: DeviceCommand): boolean {
  const transport = commandTransport(device, command);
  return !isLockedCommand(device, command) && (editsCode(transport) || transport === 'network');
}

/**
 * What a save of a new command made from `source` sends: every field of the form, as the Hub has
 * no stored command to keep one from, in the slot of `source`. A plugin command's range and
 * infrared alternative go with its code: with another code, the Hub gives the copy those of the
 * manifest entry of its name, if there is one (cmd_range.h, cmd_ir_alt.h).
 */
export function duplicateFields(
  device: Device,
  source: DeviceCommand,
  form: CommandForm,
): CommandFields {
  const transport = commandTransport(device, source);
  const netTransport = commandNetTransport(device, source);
  const { transport: slot, plugin } = commandSlot(source);
  const code = cleanCode(form.code);
  const stored = commandCode(source);
  const sameCode = code === cleanCode(stored);
  return {
    ...(slot && { transport: slot }),
    ...(plugin && { plugin }),
    ...(netTransport
      ? netCommandFields(netTransport, netForm(form))
      : {
          name: form.name.trim(),
          ...codeFields(sameCode ? stored : code),
          ...(transport === 'ir' && { repeats: form.repeats, port: form.port }),
          commandClass: form.commandClass,
        }),
    ...(transport === 'plugin' && sameCode && pluginExtras(source)),
    // The infrared alternative goes out on the command's own port and repeats, as the source's.
    ...(transport === 'plugin' &&
      sameCode &&
      source.irKeyCode && { repeats: form.repeats, port: form.port }),
  };
}

/**
 * The code of a new command. A Bluetooth script goes as `script`: sent as `raw`, the Hub would
 * store it without `isMacro`, which keeps it out of sequences.
 */
function codeFields(code: string): Pick<CommandFields, 'raw' | 'script'> {
  const script = btScriptOfCode(code);
  return script ? { script } : { raw: code };
}

/** A plugin command's value range and infrared alternative, each when it has one. */
function pluginExtras({ range, irKeyCode, irWhen }: DeviceCommand): Partial<CommandFields> {
  return {
    ...(Array.isArray(range) && { range: range.filter((n): n is number => typeof n === 'number') }),
    ...(irKeyCode && { irKeyCode }),
    ...(irWhen && { irWhen }),
  };
}

/**
 * How Test sends the code typed: as a tap of the saved command would, on the command's port,
 * else the device's (all outputs of the Hub when it has none; 0 stays 0), with the device's
 * press repeats (docs/API.md 5.1).
 */
export function testPress(device: Device, form: CommandForm, outputs = 3): CodePress {
  const all = outputs >= 7 ? IR_PORTS_ALL : 7;
  let port =
    form.port > 0 ? form.port : device.controlPort === 0 ? 0 : Number(device.controlPort) || all;
  // Test sends from the Hub: a code sent as it is never goes to a remote (docs/API.md 5.2b)
  if (port & IR_PORT_REMOTE) port = port & IR_PORTS_ALL || all;
  return {
    port,
    ...(typeof device.pressMinRepeats === 'number' && { repeats: device.pressMinRepeats }),
  };
}
