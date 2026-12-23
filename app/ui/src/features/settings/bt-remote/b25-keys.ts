import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import type { KeyState } from './b25-map';

/**
 * A key of a Bluetooth remote: `id` is the name `hub_btstack` gives it (`parse_button()` in
 * payload/source/hub_btstack/bt_remote.c) and the key of the map file.
 */
export interface BtKey {
  readonly id: string;
  /** Its name for a screen reader and the mapping sheet; digits and app names need none. */
  readonly nameKey?: MessageKey;
  /** What is printed on it, when it is not a symbol: a digit or an app's name. */
  readonly text?: string;
}

/** The key's name in the user's language, or what is printed on it. */
export function keyName(key: BtKey): string {
  if (key.nameKey === 'b25.key_consumer') return t(key.nameKey, { code: key.text! });
  return key.nameKey ? t(key.nameKey) : key.text!;
}

/** The key's name and what it does in the context, for a screen reader. */
export function keyLabel(key: BtKey, state: KeyState, action: string | null): string {
  const name = keyName(key);
  if (state === 'activity') return t('b25.key_from_activity', { key: name });
  if (state === 'unmapped' || !action) return t('b25.key_unmapped', { key: name });
  return t(state === 'mapped' ? 'b25.key_mapped' : 'b25.key_inherited', { key: name, action });
}
