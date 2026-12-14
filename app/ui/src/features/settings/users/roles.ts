import type { RadioOption } from '../../../lib/components/RadioGroup.svelte';
import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import type { UserRole } from '../../../lib/services/types';

/** The name of a role (docs/API.md 11.5). */
export function roleKey(role: UserRole): MessageKey {
  return role === 'admin' ? 'account.role_admin' : 'account.role_user';
}

/** The role choice of a new account or token, with what each may do; `user` first, the safer. */
export function roleOptions(): RadioOption[] {
  return (['user', 'admin'] as const).map((role) => ({
    value: role,
    label: t(roleKey(role)),
    description: t(role === 'admin' ? 'users.role_admin_detail' : 'users.role_user_detail'),
  }));
}
