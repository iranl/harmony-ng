import type { CommandFields } from '../../../lib/services/commands';
import { commandOf } from '../../../lib/services/devices';
import type { Device, DeviceCommand } from '../../../lib/services/types';
import { commandCode } from '../command-codes';
import {
  addChoices,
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
const CREATED: readonly CombinedTransport[] = ['bt', 'mqtt'];

/** The transports a new command of the device can be made for here, in the device's order. */
export function creatableChoices(device: Device): TransportChoice[] {
  return addChoices(device).filter(({ transport }) => CREATED.includes(transport));
}

/** A command not yet named, in the slot a new one of the choice goes to. */
function slotStub({ transport, plugin }: TransportChoice): DeviceCommand {
  return { name: '', transport, ...(plugin && { plugin }) };
}

/**
 * What a save of a new command sends: its name and code and, on a combined device, the transport
 * and plugin it goes over (docs/API.md 3.10). Another device's kind tells its transport.
 */
export function newCommandFields(
  device: Device,
  choice: TransportChoice,
  { name, code }: NewCommand,
): CommandFields {
  const { transport, plugin } = choice;
  return {
    name: name.trim(),
    raw: code,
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
