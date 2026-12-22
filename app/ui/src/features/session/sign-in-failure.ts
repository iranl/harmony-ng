import { t } from '../../lib/i18n/index.svelte';
import type { SignInFailure } from '../../lib/services/session.svelte';

/** The inline error of a refused login (docs/UI_DESIGN.md 7.7): the sign-in card, the Hub form. */
export function failureText(failure: SignInFailure): string {
  switch (failure.reason) {
    case 'invalid':
      return t('session.invalid');
    case 'locked':
      return t('session.locked', { count: failure.retryAfter });
    case 'unreachable':
      return t('session.unreachable');
    case 'sso':
      return t(`session.sso.${failure.code}`);
    case 'failed':
      return t('errors.generic', { error: failure.message });
  }
}
