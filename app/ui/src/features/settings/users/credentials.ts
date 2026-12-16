import type { MessageKey } from '../../../lib/i18n/index.svelte';

const bytes = (text: string) => new TextEncoder().encode(text).length;

/**
 * Why the Hub would refuse this account name (docs/API.md 11.1): empty, 64 bytes or more, or a
 * character outside `[A-Za-z0-9_.@+-]`. Null when it is fine. Spaces around the name do not
 * count: the forms send it trimmed, and phone keyboards add one.
 */
export function accountNameProblem(typed: string): MessageKey | null {
  const name = typed.trim();
  if (!name) return 'users.name_required';
  if (bytes(name) >= 64) return 'users.name_too_long';
  if (!/^[A-Za-z0-9_.@+-]+$/.test(name)) return 'users.name_invalid';
  return null;
}

/** Why the Hub would refuse this password: missing where one is needed, or over 128 bytes. */
export function passwordProblem(password: string, required: boolean): MessageKey | null {
  if (!password) return required ? 'users.password_required' : null;
  return bytes(password) > 128 ? 'users.password_too_long' : null;
}

/** Why the Hub would refuse this token name: empty, or over its 63 bytes (docs/API.md 11.3). */
export function tokenNameProblem(name: string): MessageKey | null {
  if (!name.trim()) return 'tokens.name_required';
  return bytes(name.trim()) > 63 ? 'tokens.name_too_long' : null;
}
