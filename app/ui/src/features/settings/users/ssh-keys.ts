import type { MessageKey } from '../../../lib/i18n/index.svelte';
import type { SshKey } from '../../../lib/services/types';

/** The key types the Hub takes in an added key (docs/API.md 11.8). */
const ADDABLE = [
  'ssh-ed25519',
  'ssh-rsa',
  'ecdsa-sha2-nistp256',
  'ecdsa-sha2-nistp384',
  'ecdsa-sha2-nistp521',
];

/** The only type the Hub's own SSH server logs in with. */
export const SERVER_KEY_TYPE = 'ssh-ed25519';

/** The Hub's SSH server logs in with this key (an older Hub sends no `usable`: go by type). */
export function sshKeyUsable(key: SshKey): boolean {
  return key.usable ?? key.type === SERVER_KEY_TYPE;
}

/**
 * Why the Hub would refuse this pasted public key, as far as the page can tell: empty, more than
 * one line, not starting with a key type it takes (key options included), or not Ed25519 while
 * `keys` holds no Ed25519 key (the first key ends the password login, and the Hub's SSH server
 * takes Ed25519 only). Null when it may be sent; the Hub checks the key data itself. One line
 * break at the end is fine (a copied file).
 */
export function sshKeyProblem(typed: string, keys: readonly SshKey[] = []): MessageKey | null {
  const text = typed.replace(/\r?\n$/, '').trim();
  if (!text) return 'ssh_keys.key_required';
  if (/[\r\n]/.test(text)) return 'ssh_keys.key_one_line';
  const type = text.split(' ', 1)[0];
  if (!ADDABLE.includes(type)) return 'ssh_keys.key_type';
  if (type !== SERVER_KEY_TYPE && !keys.some(sshKeyUsable)) {
    return 'ssh_keys.ed25519_first';
  }
  return null;
}

/**
 * Why the Hub would refuse to remove this key: it is the last one, or an Ed25519 key (usable or
 * not) with no usable key next to it. Null when it may go.
 */
export function sshKeyRemoveProblem(keys: readonly SshKey[], key: SshKey): MessageKey | null {
  const others = keys.filter((k) => k.fingerprint !== key.fingerprint);
  if (others.length === 0) return 'ssh_keys.keep_last';
  if (key.type === SERVER_KEY_TYPE && !others.some(sshKeyUsable)) {
    return 'ssh_keys.keep_last_ed25519';
  }
  return null;
}
