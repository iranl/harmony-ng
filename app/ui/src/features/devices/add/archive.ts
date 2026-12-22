import type {
  ArchiveCommand,
  ArchiveDevice,
  ArchiveManufacturer,
} from '../../../lib/services/harmony-archive';
import type { ImportCode } from './add-command';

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
export function isPowerCommand(
  device: ArchiveDevice,
  { name }: Pick<ArchiveCommand, 'name'>,
): boolean {
  return [...device.power.on, ...device.power.off].includes(name);
}

/** An archive command as the import list shows it: its protocol as what it is. */
export function archiveCode({ name, code, protocol }: ArchiveCommand): ImportCode {
  return { name, code, ...(protocol && { detail: protocol }) };
}
