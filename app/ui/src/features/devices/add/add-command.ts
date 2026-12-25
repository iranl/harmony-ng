import { isMacro, type CommandFields, type MacroDraft } from '../../../lib/services/commands';
import { fillPattern } from '../../../lib/router/match';
import { commandOf } from '../../../lib/services/devices';
import { pluginSteps } from '../../../lib/services/plugins';
import type { Device, DeviceCommand } from '../../../lib/services/types';
import { commandCode } from '../command-codes';
import {
  addChoices,
  choiceKey,
  commandPlugin,
  devicePlugins,
  nameTaken,
  onTransport,
  type ChoiceTransport,
  type TransportChoice,
} from '../devices';

/** A command a creator adds: its name and its code. */
export interface NewCommand {
  readonly name: string;
  readonly code: string;
}

/** A command a database or a pasted list offers: its code is '' when it cannot be imported. */
export interface ImportCode extends NewCommand {
  /** Why it has no code, in words. */
  readonly problem?: string;
  /** What the code is, as the database tells it (a protocol, an encoding). */
  readonly detail?: string;
}

/** An imported command as a save sends it: its name and its code. */
export function importFields({ name, code }: NewCommand): CommandFields {
  return { name, raw: code };
}

/** The transports the add-command screen has creators for. */
const CREATED: readonly ChoiceTransport[] = ['ir', 'bt', 'mqtt', 'http', 'tcp', 'plugin'];

/** The transports a new command of the device can be made for here, in the device's order. */
export function creatableChoices(device: Device): TransportChoice[] {
  return addChoices(device).filter(({ transport }) => CREATED.includes(transport));
}

/** Whether a new device came without commands and some can be added here. */
export function needsCommands(device: Device): boolean {
  return device.commands.length === 0 && creatableChoices(device).length > 0;
}

/** The infrared creators, a tab each; the address may name the one to open. */
export const IR_VIEWS = ['learn', 'paste', 'archive', 'community'] as const;
export type IrView = (typeof IR_VIEWS)[number];

/** The infrared creator an address names, else the first. */
export function irViewOf(name: string | undefined): IrView {
  return IR_VIEWS.find((view) => view === name) ?? IR_VIEWS[0];
}

/** Where commands are added to the device over the choice, on one of the infrared creators. */
export function addCommandPath(id: string, choice: TransportChoice, view?: IrView): string {
  const path = fillPattern('/devices/:id/commands/add/:transport', {
    id,
    transport: choiceKey(choice),
  });
  return view ? `${path}/${view}` : path;
}

/** A command not yet named, in the slot a new one of the choice goes to. */
function slotStub({ transport, plugin }: TransportChoice): DeviceCommand {
  return { name: '', transport, ...(plugin && { plugin }) };
}

/**
 * What a save of a new command sends: its fields and, on a combined device, the transport and
 * plugin it goes over (docs/API.md 3.10). Another device's kind tells its transport.
 */
export function newCommandFields(
  device: Device,
  { transport, plugin }: TransportChoice,
  fields: CommandFields,
): CommandFields {
  return {
    ...fields,
    name: fields.name.trim(),
    ...(device.type === 'Combined' && { transport, ...(plugin && { plugin }) }),
  };
}

/** Whether a new command of that name would share it with another in its slot (docs/API.md 3.5). */
export function nameInSlot(device: Device, choice: TransportChoice, name: string): boolean {
  return nameTaken(device, slotStub(choice), name);
}

/** The names of the device's commands with that code in the choice's slot. */
export function namesOfCode(device: Device, choice: TransportChoice, code: string): string[] {
  const wanted = code.toUpperCase();
  return device.commands
    .map(commandOf)
    .filter(
      (command) =>
        commandCode(command).toUpperCase() === wanted &&
        (device.type !== 'Combined' || onTransport(device, command, choice)),
    )
    .map(({ name }) => name);
}

/** Whether the device has that command already in the choice's slot: by its name, or its code. */
export function hasCommand(
  device: Device,
  choice: TransportChoice,
  { name, code }: NewCommand,
): boolean {
  return nameInSlot(device, choice, name) || namesOfCode(device, choice, code).length > 0;
}

/** The plugin a new command of the choice goes to: the one picked, else the device's. */
export function choicePlugin(device: Device, choice: TransportChoice): string {
  return choice.plugin ?? devicePlugins(device)[0] ?? commandPlugin(device, { name: '' });
}

/** Whether the device has a catalogue entry: a sequence by its name, as it has no code. */
export function hasCatalogued(
  device: Device,
  choice: TransportChoice,
  command: DeviceCommand,
): boolean {
  return isMacro(command)
    ? nameTaken(device, { name: '', transport: 'macro' }, command.name)
    : hasCommand(device, choice, { name: command.name, code: command.keyCode ?? '' });
}

/**
 * A plugin's sequence as a save sends it. On a combined device its steps name this plugin's
 * commands, as another plugin of the device may have one of the same name.
 */
export function catalogueMacro(device: Device, plugin: string, command: DeviceCommand): MacroDraft {
  const steps = command.macroSteps ?? [];
  return {
    name: command.name,
    oldName: '',
    commandId: '',
    commandClass: command.commandClass ?? 'auto',
    steps: device.type === 'Combined' ? pluginSteps(plugin, steps) : steps,
  };
}

/** A catalogue entry as a save sends it: its code, and its range and infrared alternative. */
export function catalogueFields({
  name,
  keyCode,
  range,
  irKeyCode,
  irWhen,
  commandClass,
}: DeviceCommand): CommandFields {
  return {
    name,
    raw: keyCode ?? '',
    ...(Array.isArray(range) && { range: range.filter((n): n is number => typeof n === 'number') }),
    ...(irKeyCode && { irKeyCode }),
    ...(irWhen && { irWhen }),
    ...(commandClass && { commandClass }),
  };
}
