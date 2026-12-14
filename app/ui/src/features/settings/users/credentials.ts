import type { MessageKey } from '../../../lib/i18n/index.svelte';

const bytes = (text: string) => new TextEncoder().encode(text).length;

/**
 * Why the Hub would refuse this account name (docs/API.md 11.1): empty, 32 bytes or more, or a
 * `:` or line break, which its password hash and account file cannot hold. Null when it is fine.
 */
export function accountNameProblem(name: string): MessageKey | null {
  if (!name.trim()) return 'users.name_required';
  if (bytes(name) >= 32) return 'users.name_too_long';
  if (/[:\r\n]/.test(name)) return 'users.name_invalid';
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
