<script lang="ts">
  import { getAuth } from '../../lib/services/auth.svelte';
  import NativeHubSwitch from './NativeHubSwitch.svelte';
  import { untrack } from 'svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { isAdminOnly } from '../../lib/router/routes';
  import { appSession } from '../../lib/services/app-hub';
  import { getHub } from '../../lib/services/hub.svelte';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import { appHubUpdate } from '../update/hub-update.svelte';
  import { settingsSections } from './sections';
  import { SettingsStatus } from './status-lines.svelte';

  let {
    session = appSession(),
    status = new SettingsStatus(getHub(), appHubUpdate()),
  }: {
    session?: Pick<SessionStore, 'status' | 'username' | 'role'>;
    status?: Pick<SettingsStatus, 'lines' | 'load' | 'connected'>;
  } = $props();

  // The rows these lines describe are an admin's, and their reads are admin only; they wait for
  // the Hub to answer.
  let loaded = false;
  $effect(() => {
    if (session.role !== 'admin' || !status.connected || loaded) return;
    loaded = true;
    untrack(() => status.load());
  });

  const native = getAuth();

  // The user role sees only the pages it may open; a signed-in admin sees which ones it alone has
  // (docs/UI_DESIGN.md 8, Badge). With sign-in off everybody is admin, so nothing is marked.
  const allSections = settingsSections.map((section) => ({
    ...section,
    adminOnly: isAdminOnly(`/settings/${section.id}`),
  }));
  const sections = $derived(
    allSections.filter(
      (section) =>
        !(native && section.id === 'hubs') && !(section.adminOnly && session.role === 'user'),
    ),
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
{#if native?.notice}<p role="status">{native.notice}</p>{/if}
{#if native}
  <NativeHubSwitch windows={native.windows} />
{/if}
<ListGroup label={t('nav.settings')}>
  {#each sections as section (section.id)}
    <ListRow
      title={t(section.titleKey)}
      subtitle={section.id === 'users' ? usersStatus : status.lines[section.id]}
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
