<script lang="ts">
  import moreIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import userIcon from '@phosphor-icons/core/assets/regular/user.svg?raw';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Menu from '../../../lib/components/Menu.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { deleteAccount, saveAccount, type AccessHttp } from '../../../lib/services/access';
  import type { HubAccount, HubAccounts, UserRole } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { accountNameProblem, passwordProblem } from './credentials';
  import { roleKey, roleOptions } from './roles';

  /**
   * The Hub's accounts with their role (docs/UI_INVENTORY.md 16.11 and section 21): add one with
   * its role, change a role, delete. The account signed in here and the last administrator are
   * left alone: the Hub keeps at least one admin, and this device would lose its own session.
   */
  interface Props {
    http: AccessHttp;
    accounts: HubAccounts;
    signedIn: string | null;
    onchanged: () => Promise<void>;
  }

  let { http, accounts, signedIn, onchanged }: Props = $props();

  const userPaths = phosphorPaths(userIcon);
  const plusPaths = phosphorPaths(plusIcon);
  const morePaths = phosphorPaths(moreIcon);

  let adding = $state(false);
  let name = $state('');
  let password = $state('');
  let role = $state<UserRole>('user');
  let showErrors = $state(false);
  let busy = $state(false);
  let failure = $state<string | null>(null);
  let deleting = $state<HubAccount | null>(null);

  const admins = $derived(accounts.users.filter((account) => account.role === 'admin').length);
  // POST /api/users on a name already there changes that account: a new one must not.
  const nameError = $derived(
    accountNameProblem(name) ??
      (accounts.users.some((account) => account.username === name.trim())
        ? 'users.name_taken'
        : null),
  );
  const passwordError = $derived(passwordProblem(password, true));

  function actionsFor(account: HubAccount) {
    const lastAdmin = account.role === 'admin' && admins === 1;
    if (account.username === signedIn || lastAdmin) return [];
    return [
      {
        id: 'role',
        label: t(account.role === 'admin' ? 'users.make_user' : 'users.make_admin'),
      },
      { id: 'delete', label: t('actions.delete') },
    ];
  }

  function openAdd(): void {
    adding = true;
    name = '';
    password = '';
    role = 'user';
    showErrors = false;
    failure = null;
  }

  async function add(): Promise<void> {
    showErrors = true;
    if (nameError || passwordError) return;
    busy = true;
    failure = null;
    try {
      await saveAccount(http, { username: name.trim(), password, role });
      adding = false;
      password = '';
      appSnackbar().show(t('users.added', { name: name.trim() }));
      await onchanged();
    } catch (error) {
      failure = errorMessage(error);
    } finally {
      busy = false;
    }
  }

  async function act(account: HubAccount, action: string): Promise<void> {
    if (action === 'delete') {
      deleting = account;
      return;
    }
    const next: UserRole = account.role === 'admin' ? 'user' : 'admin';
    await change(() => saveAccount(http, { username: account.username, role: next }));
  }

  async function remove(): Promise<void> {
    const account = deleting;
    deleting = null;
    if (account) await change(() => deleteAccount(http, account.username));
  }

  async function change(request: () => Promise<void>): Promise<void> {
    try {
      await request();
    } catch (error) {
      appSnackbar().show(t('errors.generic', { error: errorMessage(error) }));
    }
    await onchanged();
  }
</script>

<SectionLabel label={t('users.accounts')} id="accounts-label" />
<ListGroup labelledby="accounts-label">
  {#each accounts.users as account (account.username)}
    {@const actions = actionsFor(account)}
    <ListRow
      title={account.username}
      subtitle={t(roleKey(account.role))}
      badge={account.username === signedIn ? t('users.you') : undefined}
    >
      {#snippet leading()}
        <IconTile>
          {#snippet icon()}<Icon paths={userPaths} />{/snippet}
        </IconTile>
      {/snippet}
      {#snippet trailing()}
        {#if actions.length}
          <Menu
            label={t('users.account_actions', { name: account.username })}
            items={actions}
            onselect={(id) => void act(account, id)}
          >
            {#snippet trigger()}<Icon paths={morePaths} />{/snippet}
          </Menu>
        {/if}
      {/snippet}
    </ListRow>
  {/each}
  <ListRow title={t('users.add')} onclick={openAdd}>
    {#snippet leading()}
      <IconTile>
        {#snippet icon()}<Icon paths={plusPaths} />{/snippet}
      </IconTile>
    {/snippet}
  </ListRow>
</ListGroup>

<FormSheet
  open={adding}
  title={t('users.add')}
  closeLabel={t('actions.close')}
  submitLabel={t('users.add_submit')}
  {busy}
  error={failure}
  onsubmit={() => void add()}
  onclose={() => {
    adding = false;
    password = '';
  }}
>
  <TextField
    label={t('session.username')}
    autocomplete="off"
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
    error={showErrors && passwordError ? t(passwordError) : undefined}
    bind:value={password}
  />
  <RadioGroup
    label={t('users.role')}
    options={roleOptions()}
    value={role}
    onchange={(value) => (role = value as UserRole)}
  />
</FormSheet>

<Dialog
  open={deleting !== null}
  destructive
  title={t('users.delete_title', { name: deleting?.username ?? '' })}
  message={t('users.delete_message')}
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void remove()}
  oncancel={() => (deleting = null)}
/>
