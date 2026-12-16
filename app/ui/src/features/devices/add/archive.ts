import type { CommandFields } from '../../../lib/services/commands';
import type {
  ArchiveCommand,
  ArchiveDevice,
  ArchiveManufacturer,
} from '../../../lib/services/harmony-archive';

/** How many names a typed text proposes (legacy `searchHarmonyManufacturers`). */
const SUGGESTIONS = 50;

/** The names that start with the text, then those that hold it, case aside. */
export function suggest<T>(items: readonly T[], text: string, name: (item: T) => string): T[] {
  const typed = text.trim().toLowerCase();
  if (typed === '') return items.slice(0, SUGGESTIONS);
  const starting: T[] = [];
  const holding: T[] = [];
  for (const item of items) {
    const low = name(item).toLowerCase();
    if (low.startsWith(typed)) starting.push(item);
    else if (low.includes(typed)) holding.push(item);
  }
  return [...starting, ...holding].slice(0, SUGGESTIONS);
}

/** The manufacturer named exactly (case aside), as a datalist pick or typing gives it. */
export function named(
  manufacturers: readonly ArchiveManufacturer[],
  text: string,
): ArchiveManufacturer | undefined {
  const typed = text.trim().toLowerCase();
  return manufacturers.find(({ name }) => name.toLowerCase() === typed);
}

/** Whether a command is one of the model's power commands. */
export function isPowerCommand(device: ArchiveDevice, command: ArchiveCommand): boolean {
  return [...device.power.on, ...device.power.off].includes(command.name);
}

/** An archive command as a save sends it: its name and its code. */
export function archiveFields({ name, code }: ArchiveCommand): CommandFields {
  return { name, raw: code };
}
