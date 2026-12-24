import type { SelectOption } from '../../../lib/components/SelectField.svelte';
import type { DeviceCommand } from '../../../lib/services/types';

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
