import type { SelectOption } from '../../../lib/components/SelectField.svelte';
import type { Device, DeviceCommand } from '../../../lib/services/types';

/** The devices of a select, by id. */
export function deviceOptions(devices: readonly Device[]): SelectOption[] {
  return devices.map((device) => ({ value: String(device.id), label: device.name }));
}

/**
 * A device's commands for a select, each picked by its place: one name can be on two transports
 * (a combined device, docs/API.md 3.10), which the label then names.
 */
export function commandChoices(commands: readonly DeviceCommand[]): SelectOption[] {
  return commands.map((command, index) => ({
    value: String(index),
    label: command.transport
      ? `${command.name} [${command.transport.toUpperCase()}]`
      : command.name,
  }));
}
