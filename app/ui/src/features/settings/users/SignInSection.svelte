<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { AccessCheck } from '../../../lib/services/access-check.svelte';
  import { setSignIn, type AccessHttp } from '../../../lib/services/access';
  import type { SessionStore } from '../../../lib/services/session.svelte';
  import type { HubAccounts } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { accountNameProblem, passwordProblem } from './credentials';

  /**
   * The sign-in switch and the administrator account (docs/UI_INVENTORY.md 16.10). Turning
   * sign-in on, or changing the password or name of the admin signed in here, ends this device's
   * session: the app signs in again with what was just typed, so the user stays on the page.
   */
  interface Props {
    http: AccessHttp;
    session: Pick<SessionStore, 'status' | 'username' | 'signIn' | 'refresh'>;
    check: Pick<AccessCheck, 'set'>;
    accounts: HubAccounts;
    onchanged: () => Promise<void>;
  }

  let { http, session, check, accounts, onchanged }: Props = $props();

  // The Hub's `auth` action works on the first administrator account, as the legacy UI shows it.
  const adminAccount = $derived(accounts.users.find((account) => account.role === 'admin') ?? null);
  // Follows the Hub, and the user's tap until the change is confirmed or cancelled.
  let switchOn = $derived(accounts.auth_enabled);
  let sheet = $state<'turn-on' | 'edit' | null>(null);
  let turningOff = $state(false);
  let name = $state('');
  let password = $state('');
  let showErrors = $state(false);
  let busy = $state(false);
  let failure = $state<string | null>(null);

  const renamed = $derived(adminAccount !== null && name.trim() !== adminAccount.username);
  // A password is needed to make the account, and to rename it (docs/API.md 11.6).
  // Skip the charset rule when keeping an existing account's stored name.
  const nameError = $derived(adminAccount === null || renamed ? accountNameProblem(name) : null);
  const passwordError = $derived(passwordProblem(password, adminAccount === null || renamed));

  function openSheet(mode: 'turn-on' | 'edit'): void {
    sheet = mode;
    name = adminAccount?.username ?? 'admin';
    password = '';
    showErrors = false;
    failure = null;
  }

  function closeSheet(): void {
    sheet = null;
    password = '';
    switchOn = accounts.auth_enabled;
  }

  async function save(): Promise<void> {
    showErrors = true;
    if (nameError || passwordError || !sheet) return;
    const turnOn = sheet === 'turn-on';
    const username = name.trim();
    const ownAccount =
      session.status === 'signed-in' && session.username === adminAccount?.username;
    busy = true;
    failure = null;
    try {
      const reply = await setSignIn(http, {
        enabled: turnOn ? true : undefined,
        username,
        password: password || undefined,
      });
      if (turnOn) check.set(reply.to_check);
      if (turnOn || (ownAccount && (password || renamed))) await signInAgain(username);
      sheet = null;
      password = '';
      appSnackbar().show(t(turnOn ? 'users.sign_in_turned_on' : 'users.admin_saved'));
      await onchanged();
    } catch (error) {
      failure = errorMessage(error);
    } finally {
      busy = false;
    }
  }

  /** This device's session ended: without a password, or when it fails, the shell asks for it. */
  async function signInAgain(username: string): Promise<void> {
    if (password) {
      try {
        await session.signIn(username, password);
        return;
      } catch {
        // The sign-in card shows why.
      }
    }
    await session.refresh();
  }

  async function turnOff(): Promise<void> {
    turningOff = false;
    try {
      await setSignIn(http, { enabled: false });
      await session.refresh();
      appSnackbar().show(t('users.sign_in_turned_off'));
      await onchanged();
    } catch (error) {
      appSnackbar().show(t('errors.generic', { error: errorMessage(error) }));
    }
    switchOn = accounts.auth_enabled;
  }
</script>

<SectionLabel label={t('users.sign_in')} id="sign-in-label" />
<SwitchRow
  label={t('users.require_sign_in')}
  description={t(accounts.auth_enabled ? 'users.require_on' : 'users.require_off')}
  bind:checked={switchOn}
  onchange={(on) => (on ? openSheet('turn-on') : (turningOff = true))}
/>
<ListGroup labelledby="sign-in-label">
  <ListRow
    title={adminAccount?.username ?? t('users.no_admin')}
    subtitle={t('users.admin_account')}
  >
    {#snippet trailing(titleId)}
      <Button context={titleId} size="small" variant="tonal" onclick={() => openSheet('edit')}>
        {t(adminAccount ? 'users.change' : 'users.set_up')}
      </Button>
    {/snippet}
  </ListRow>
</ListGroup>

<FormSheet
  open={sheet !== null}
  title={t(sheet === 'turn-on' ? 'users.turn_on_title' : 'users.admin_title')}
  closeLabel={t('actions.close')}
  submitLabel={t(sheet === 'turn-on' ? 'users.turn_on' : 'actions.save')}
  message={sheet === 'turn-on' ? t('users.turn_on_message') : undefined}
  {busy}
  error={failure}
  onsubmit={() => void save()}
  onclose={closeSheet}
>
  <TextField
    label={t('users.admin_name')}
    autocomplete="username"
    autocapitalize="none"
    spellcheck="false"
    error={showErrors && nameError ? t(nameError) : undefined}
    bind:value={name}
  />
  <TextField
    label={t('session.password')}
    type="password"
    autocomplete="new-password"
    showPasswordLabel={t('actions.show_password')}
    hidePasswordLabel={t('actions.hide_password')}
    hint={adminAccount && !renamed ? t('users.password_keep') : undefined}
    error={showErrors && passwordError ? t(passwordError) : undefined}
    bind:value={password}
  />
</FormSheet>

<Dialog
  open={turningOff}
  destructive
  title={t('users.turn_off_title')}
  message={t('users.turn_off_message')}
  confirmLabel={t('users.turn_off')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void turnOff()}
  oncancel={() => {
    turningOff = false;
    switchOn = accounts.auth_enabled;
  }}
/>
