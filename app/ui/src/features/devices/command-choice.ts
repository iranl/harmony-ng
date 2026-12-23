import { commandBadge, type CommandMatch } from './devices';

/** A device and the place of one of its commands; -1 while no command is chosen. */
export interface CommandChoice {
  deviceId: string;
  slot: number;
}

/** The fields the button forms keep a choice in: the place as text, empty for none. */
interface CommandFields {
  deviceId: string;
  commandIndex: string;
}

export function choiceOf({ deviceId, commandIndex }: CommandFields): CommandChoice {
  return { deviceId, slot: commandIndex === '' ? -1 : Number(commandIndex) };
}

/** A form's fields after a pick: the fixed value (docs/API.md 12.4) was the other command's. */
export function pickedFields({ device, slot }: CommandMatch): CommandFields & { value: string } {
  return { deviceId: String(device.id), commandIndex: String(slot), value: '' };
}

export function isChosen({ device, slot }: CommandMatch, choice: CommandChoice): boolean {
  return String(device.id) === choice.deviceId && slot === choice.slot;
}

/** A sequence, or the transport that tells two commands of one name apart (docs/API.md 3.10). */
export function choiceBadge({ device, command }: CommandMatch): string | undefined {
  return commandBadge(device, command) ?? command.transport?.toUpperCase();
}
