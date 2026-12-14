<script lang="ts">
  import { untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import {
    checkItems,
    type AccessCheck,
    type CheckItem,
  } from '../../../lib/services/access-check.svelte';
  import { deleteAccount, revokeAccessToken, type AccessHttp } from '../../../lib/services/access';
  import { HubError } from '../../../lib/services/http';
  import { errorMessage } from '../../../lib/util/errors';
  import { roleKey } from './roles';

  /**
   * The accounts and tokens to check after sign-in was turned on (docs/UI_INVENTORY.md 18.05):
   * opens by itself once an admin is signed in, then a banner opens it again while something is
   * left. Delete per item; Keep all puts the list away. One already gone counts as deleted.
   */
  interface Props {
    http: AccessHttp;
    check: AccessCheck;
    signedIn: string | null;
    onchanged: () => Promise<void>;
  }

  let { http, check, signedIn, onchanged }: Props = $props();

  let open = $state(false);
  let failure = $state<string | null>(null);

  const items = $derived(check.list ? checkItems(check.list, signedIn) : []);
  const unreadable = $derived(check.list?.tokens_unreadable === true);
  const pending = $derived(items.length > 0 || unreadable);

  // A new list (the switch just made, or kept until this admin signed in) opens at once.
  $effect(() => {
    if (check.list) untrack(() => (open = true));
  });

  function label(item: CheckItem): string {
    const role = t(roleKey(item.role));
    if (item.kind === 'account') return t('access_check.account', { name: item.id, details: role });
    const owner = item.ownerGone ? t('access_check.owner_gone') : item.owner;
    const details = [role, owner].filter(Boolean).join(', ');
    return t('access_check.token', { name: item.name, details });
  }

  async function remove(item: CheckItem): Promise<void> {
    failure = null;
    try {
      if (item.kind === 'account') await deleteAccount(http, item.id);
      else await revokeAccessToken(http, item.id);
    } catch (error) {
      if (!(error instanceof HubError && error.status === 404)) {
        failure = t('access_check.failed', { name: label(item), error: errorMessage(error) });
        return;
      }
    }
    check.remove(item);
    await onchanged();
  }

  function keepAll(): void {
    check.clear();
    open = false;
  }
</script>

{#if pending}
  <Banner
    tone="warning"
    message={t('access_check.banner')}
    action={{ label: t('access_check.open'), onclick: () => (open = true) }}
  />
{/if}

<Sheet
  open={open && pending}
  title={t('access_check.title')}
  closeLabel={t('actions.close')}
  onclose={() => (open = false)}
>
  <div class="check">
    <p class="note">{t('access_check.message')}</p>
    {#if unreadable}
      <p class="note">{t('access_check.tokens_unreadable')}</p>
    {/if}
    {#if items.length}
      <ListGroup label={t('access_check.title')}>
        {#each items as item (`${item.kind}:${item.id}`)}
          <ListRow title={label(item)}>
            {#snippet trailing()}
              <Button
                size="small"
                variant="tonal"
                aria-label={t('access_check.delete', { name: label(item) })}
                onclick={() => void remove(item)}
              >
                {t('actions.delete')}
              </Button>
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>
    {/if}
    {#if failure}
      <p class="error" role="alert">{failure}</p>
    {/if}
    <Button onclick={keepAll}>{t('access_check.keep_all')}</Button>
  </div>
</Sheet>

<style>
  .check {
    display: flex;
    flex-direction: column;
    align-items: stretch;
    gap: var(--space-4);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }

  .error {
    margin: 0;
    color: var(--error);
    font-size: var(--size-body);
  }
</style>
