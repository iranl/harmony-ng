import type { CommandFields } from '../../../lib/services/commands';
import { commandOf } from '../../../lib/services/devices';
import type { Device, DeviceCommand } from '../../../lib/services/types';
import { commandCode } from '../command-codes';
import {
  addChoices,
  commandPlugin,
  devicePlugins,
  nameTaken,
  onTransport,
  type CombinedTransport,
  type TransportChoice,
} from '../devices';

/** A command a creator adds: its name and its code. */
export interface NewCommand {
  readonly name: string;
  readonly code: string;
}

/** The transports the add-command screen has creators for. */
const CREATED: readonly CombinedTransport[] = ['ir', 'bt', 'mqtt', 'http', 'tcp', 'plugin'];

/** The transports a new command of the device can be made for here, in the device's order. */
export function creatableChoices(device: Device): TransportChoice[] {
  return addChoices(device).filter(({ transport }) => CREATED.includes(transport));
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

/** Whether the device has that command already in the choice's slot: by its name, or its code. */
export function hasCommand(
  device: Device,
  choice: TransportChoice,
  { name, code }: NewCommand,
): boolean {
  if (nameInSlot(device, choice, name)) return true;
  const wanted = code.toUpperCase();
  return device.commands
    .map(commandOf)
    .some(
      (command) =>
        commandCode(command).toUpperCase() === wanted &&
        (device.type !== 'Combined' || onTransport(device, command, choice)),
    );
}

/** The plugin a new command of the choice goes to: the one picked, else the device's. */
export function choicePlugin(device: Device, choice: TransportChoice): string {
  return choice.plugin ?? devicePlugins(device)[0] ?? commandPlugin(device, { name: '' });
}

/** A catalogue entry as a save sends it: its code, and its range and infrared alternative. */
export function catalogueFields({
  name,
  keyCode,
  range,
  irKeyCode,
  irWhen,
}: DeviceCommand): CommandFields {
  return {
    name,
    raw: keyCode ?? '',
    ...(Array.isArray(range) && { range: range.filter((n): n is number => typeof n === 'number') }),
    ...(irKeyCode && { irKeyCode }),
    ...(irWhen && { irWhen }),
  };
}
