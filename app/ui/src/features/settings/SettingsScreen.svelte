<script lang="ts">
  import Icon from '../../lib/components/Icon.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { appSession } from '../../lib/services/app-hub';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import { settingsSections } from './sections';

  let { session = appSession() }: { session?: Pick<SessionStore, 'status' | 'username'> } =
    $props();

  // Each row gets its status line with its page; Users and access already has the session.
  const usersStatus = $derived(
    session.status === 'signed-in'
      ? t('account.signed_in', { name: session.username ?? '' })
      : session.status === 'open'
        ? t('account.open')
        : undefined,
  );
</script>

<ScreenTitle title={t('nav.settings')} />
<ListGroup label={t('nav.settings')}>
  {#each settingsSections as section (section.id)}
    <ListRow
      title={t(section.titleKey)}
      subtitle={section.id === 'users' ? usersStatus : undefined}
      href={`#/settings/${section.id}`}
      chevron
    >
      {#snippet leading()}
        <IconTile>
          {#snippet icon()}<Icon paths={section.icon} />{/snippet}
        </IconTile>
      {/snippet}
    </ListRow>
  {/each}
</ListGroup>
