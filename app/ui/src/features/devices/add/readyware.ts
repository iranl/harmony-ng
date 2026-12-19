import type { MessageKey } from '../../../lib/i18n/index.svelte';
import { isRecord } from '../../../lib/util/guards';
import type { ImportCode } from './add-command';

/**
 * A HarmonyNG JSON export of ReadyWare's Remote Finder, a batch export's `commands`, or one command, each a name and its `raw`
 * Pronto code. Only learned, modulated Pronto is taken; a name seen before (case aside) and an
 * unusable entry are skipped. The file is untrusted: the screen shows it as text and the Hub
 * checks every code again.
 */

/** A file of more bytes is refused unread. */
export const READYWARE_FILE_LIMIT = 4_000_000;

/** Remote Finder, opened in the browser with the search text. */
export function readyWareFinder(query: string): string {
  const term = query.trim().slice(0, 80);
  const base = 'https://readyware.net/signal-editor.html';
  return term ? `${base}?q=${encodeURIComponent(term)}#finder` : `${base}#finder`;
}

/** A refusal of the file, as a message key of `command_add`. */
export class ReadyWareError extends Error {
  constructor(readonly key: MessageKey) {
    super(key);
    this.name = 'ReadyWareError';
  }
}

const byteLength = (text: string) => new TextEncoder().encode(text).length;
// eslint-disable-next-line no-control-regex
const CONTROL_OR_ANGLE = /[\u0000-\u001f\u007f-\u009f<>]/;

/** The command as the import list shows it; null unless a usable name and learned Pronto. */
export function readyWareCode(name: unknown, code: unknown): ImportCode | null {
  if (typeof name !== 'string' || typeof code !== 'string') return null;
  const label = name.trim();
  if (label === '' || byteLength(label) > 96 || CONTROL_OR_ANGLE.test(label)) return null;
  if (byteLength(code) >= 16384) return null;
  const words = code.trim().split(/\s+/);
  if (words.length < 6 || words[0] !== '0000') return null;
  if (!words.every((word) => /^[0-9a-fA-F]{4}$/.test(word))) return null;
  const carrier = parseInt(words[1]!, 16);
  const intro = parseInt(words[2]!, 16);
  const repeats = parseInt(words[3]!, 16);
  if (carrier < 16 || carrier > 1024 || intro + repeats <= 0) return null;
  if (words.length !== 4 + 2 * (intro + repeats)) return null;
  if (words.slice(4).includes('0000')) return null;
  return { name: label, code: words.join(' ').toUpperCase(), detail: 'Pronto' };
}

/** The commands of an export's text, and how many of its entries were skipped. */
export function readReadyWare(text: string): { commands: ImportCode[]; skipped: number } {
  if (byteLength(text) > READYWARE_FILE_LIMIT)
    throw new ReadyWareError('command_add.readyware_not_json');
  let data: unknown;
  try {
    data = JSON.parse(text);
  } catch {
    throw new ReadyWareError('command_add.readyware_not_json');
  }
  if (!isRecord(data) || Array.isArray(data)) {
    throw new ReadyWareError('command_add.readyware_not_json');
  }
  const rows = Array.isArray(data['commands']) ? (data['commands'] as unknown[]) : [data];
  const seen = new Set<string>();
  const commands: ImportCode[] = [];
  for (const row of rows) {
    if (!isRecord(row)) continue;
    const command = readyWareCode(row['name'], row['raw']);
    if (!command || seen.has(command.name.toLowerCase())) continue;
    seen.add(command.name.toLowerCase());
    commands.push(command);
  }
  if (commands.length === 0) throw new ReadyWareError('command_add.readyware_none');
  return { commands, skipped: rows.length - commands.length };
}
