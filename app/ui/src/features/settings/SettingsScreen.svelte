<script lang="ts">
  import Icon from '../../lib/components/Icon.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { isAdminOnly } from '../../lib/router/routes';
  import { appSession } from '../../lib/services/app-hub';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import { settingsSections } from './sections';

  let { session = appSession() }: { session?: Pick<SessionStore, 'status' | 'username' | 'role'> } =
    $props();

  // The user role sees only the pages it may open; a signed-in admin sees which ones it alone has
  // (docs/UI_DESIGN.md 8, Badge). With sign-in off everybody is admin, so nothing is marked.
  const allSections = settingsSections.map((section) => ({
    ...section,
    adminOnly: isAdminOnly(`/settings/${section.id}`),
  }));
  const sections = $derived(
    allSections.filter((section) => !(section.adminOnly && session.role === 'user')),
  );
  const markAdminOnly = $derived(session.status === 'signed-in' && session.role === 'admin');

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
  {#each sections as section (section.id)}
    <ListRow
      title={t(section.titleKey)}
      subtitle={section.id === 'users' ? usersStatus : undefined}
      badge={markAdminOnly && section.adminOnly ? t('access.admin') : undefined}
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
