<script lang="ts">
  import userIcon from '@phosphor-icons/core/assets/regular/user-circle.svg?raw';
  import { untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { appAccessCheck, type AccessCheck } from '../../../lib/services/access-check.svelte';
  import { getAccounts, type AccessHttp } from '../../../lib/services/access';
  import { appHubHttp, appSession } from '../../../lib/services/app-hub';
  import type { SessionStore } from '../../../lib/services/session.svelte';
  import type { HubAccounts } from '../../../lib/services/types';
  import AccessCheckSection from './AccessCheckSection.svelte';
  import AccountsSection from './AccountsSection.svelte';
  import OidcSection from './OidcSection.svelte';
  import SignInSection from './SignInSection.svelte';
  import SshKeysSection from './SshKeysSection.svelte';
  import { roleKey } from './roles';
  import TokensSection from './TokensSection.svelte';

  /**
   * Users and access (docs/UI_DESIGN.md 7.6): the account signed in on this device and its own
   * tokens for every role; the sign-in switch, the administrator account, the accounts and every
   * token for an admin (docs/UI_INVENTORY.md 16.10 to 16.13, 18.05), and the Hub's SSH keys
   * (docs/API.md 11.8).
   */
  let {
    session = appSession(),
    http = appHubHttp,
    check = appAccessCheck(),
  }: {
    session?: Pick<SessionStore, 'status' | 'username' | 'role' | 'signIn' | 'signOut' | 'refresh'>;
    http?: AccessHttp;
    check?: AccessCheck;
  } = $props();

  const userPaths = phosphorPaths(userIcon);
  let confirming = $state(false);
  let accounts = $state.raw<HubAccounts | null>(null);
  let loadFailed = $state(false);

  // With sign-in off everybody is admin: the switch and the accounts are there to turn it on.
  const admin = $derived(session.role === 'admin');

  async function loadAccounts(): Promise<void> {
    try {
      accounts = await getAccounts(http);
      loadFailed = false;
    } catch {
      loadFailed = true;
    }
  }

  // The role is known once the Hub answered, which may be after the page opened.
  let requested = false;
  $effect(() => {
    if (!admin || requested) return;
    requested = true;
    untrack(() => void loadAccounts());
  });

  function signOut(): void {
    confirming = false;
    // Signed out here at once: the shell then shows the sign-in card over this page.
    void session.signOut();
  }
</script>

{#if session.status === 'signed-in' || session.status === 'open'}
  <SectionLabel label={t('account.title')} id="account-label" />
  <ListGroup labelledby="account-label">
    {#if session.status === 'signed-in'}
      <ListRow
        title={session.username ?? ''}
        subtitle={t(roleKey(session.role ?? 'user'))}
        {leading}
      >
        {#snippet trailing()}
          <Button size="small" variant="tonal" onclick={() => (confirming = true)}>
            {t('account.sign_out')}
          </Button>
        {/snippet}
      </ListRow>
    {:else}
      <ListRow title={t('account.open')} subtitle={t('account.open_detail')} {leading} />
    {/if}
  </ListGroup>

  {#if admin}
    <AccessCheckSection {http} {check} signedIn={session.username} onchanged={loadAccounts} />
    {#if loadFailed}
      <Banner
        tone="error"
        message={t('users.load_failed')}
        action={{ label: t('actions.retry'), onclick: () => void loadAccounts() }}
      />
    {:else if accounts}
      <SignInSection {http} {session} {check} {accounts} onchanged={loadAccounts} />
      <OidcSection {http} authEnabled={accounts.auth_enabled} />
      <AccountsSection {http} {accounts} signedIn={session.username} onchanged={loadAccounts} />
      <SshKeysSection {http} />
    {/if}
  {/if}

  {#if session.status === 'signed-in'}
    <TokensSection {http} role={session.role ?? 'user'} />
  {:else}
    <SectionLabel label={t('tokens.title')} />
    <p class="note">{t('tokens.need_sign_in')}</p>
  {/if}
{/if}

<Dialog
  open={confirming}
  title={t('account.sign_out_title')}
  message={t('account.sign_out_message')}
  confirmLabel={t('account.sign_out')}
  cancelLabel={t('actions.cancel')}
  onconfirm={signOut}
  oncancel={() => (confirming = false)}
/>

{#snippet leading()}
  <IconTile>
    {#snippet icon()}<Icon paths={userPaths} />{/snippet}
  </IconTile>
{/snippet}

<style>
  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }
</style>
