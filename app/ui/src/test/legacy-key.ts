import { EDITABLE_KEYS, KEYPAD_KEY } from '../features/remote/layout';
import { isRoleCommand, type KeyRole } from '../features/remote/keys';
import { legacyCaption } from '../features/remote/legacy-layout';
import type { LayoutButton } from '../lib/services/remote-layouts';

/** A key's cell in the legacy grid as the app's first editor saved it (4.0 betas). */
export function asKey({ label, ...cell }: LayoutButton, role: KeyRole): LayoutButton {
  const caption =
    label ??
    (isRoleCommand(role, cell.command)
      ? legacyCaption(EDITABLE_KEYS.get(role)!)?.label
      : undefined);
  return { ...cell, ...(caption && { label: caption }), [KEYPAD_KEY]: role } as LayoutButton;
}
