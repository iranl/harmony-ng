import type { MessageKey } from '../../../lib/i18n/index.svelte';
import { rawFromSignedTimings } from '../../../lib/services/ir-codes';
import { cleanCode, irProtocol } from '../command-codes';

/**
 * A pasted infrared code as the Hub sends it (UI_INVENTORY 7.4.04): Pronto hex, a Harmony raw
 * code or a `G:` keycode as it is (`irProtocol`), or timings in microseconds (`9000 -4500 …`,
 * commas and brackets allowed) as a raw code at 38 kHz; '' for anything else.
 */
export function pastedCode(text: string): string {
  const code = cleanCode(text);
  if (irProtocol(code)) return code;
  // A Pronto code cut short, which timings would otherwise read.
  if (/^0000 /.test(code)) return '';
  const words = code
    .replace(/[[\],]/g, ' ')
    .trim()
    .split(/\s+/)
    .filter((word) => word !== '');
  if (words.length < 4 || !words.every((word) => /^[+-]?\d+(\.\d+)?$/.test(word))) return '';
  return rawFromSignedTimings(words.map(Number));
}

/** Why a pasted code cannot be saved or sent; null when it can. */
export function pasteProblem(text: string): MessageKey | null {
  if (text.trim() === '') return 'command_add.paste_required';
  return pastedCode(text) ? null : 'command_add.paste_unreadable';
}
