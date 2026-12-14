<script lang="ts">
  import userIcon from '@phosphor-icons/core/assets/regular/user-circle.svg?raw';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { appSession } from '../../lib/services/app-hub';
  import type { SessionStore } from '../../lib/services/session.svelte';

  /**
   * Users and access (docs/UI_DESIGN.md 7.6): the account signed in on this device. Users, roles,
   * tokens and the sign-in switch come later on this page.
   */
  let {
    session = appSession(),
  }: { session?: Pick<SessionStore, 'status' | 'username' | 'role' | 'signOut'> } = $props();

  const userPaths = phosphorPaths(userIcon);
  let confirming = $state(false);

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
        subtitle={t(session.role === 'admin' ? 'account.role_admin' : 'account.role_user')}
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
