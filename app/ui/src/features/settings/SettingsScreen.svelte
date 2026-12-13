<script lang="ts">
  import Icon from '../../lib/components/Icon.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { formatNumber, t } from '../../lib/i18n/index.svelte';
  import { isAdminOnly } from '../../lib/router/routes';
  import { appSession } from '../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import { batteryReport, isRemote } from '../../lib/services/rf-status';
  import { settingsSections } from './sections';

  let {
    session = appSession(),
    hub = getHub(),
  }: {
    session?: Pick<SessionStore, 'status' | 'username' | 'role'>;
    hub?: Pick<HubStore, 'rfStatus'>;
  } = $props();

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

  // Each row gets its status line with its page; Users and access and Remotes have theirs.
  const usersStatus = $derived(
    session.status === 'signed-in'
      ? t('account.signed_in', { name: session.username ?? '' })
      : session.status === 'open'
        ? t('account.open')
        : undefined,
  );

  // "Harmony Elite · 87% · In sync" (docs/UI_DESIGN.md 7.6), from the pushed RF status.
  const remotesStatus = $derived.by(() => {
    const status = hub.rfStatus;
    if (!status) return undefined;
    if (!status.running) return t('rf.summary_off');
    const paired = status.slots.filter(isRemote);
    if (paired.length === 0) return t('rf.summary_none');
    const sync = t(
      paired.some((slot) => slot.in_sync === false) ? 'rf.update_pending' : 'rf.in_sync',
    );
    if (paired.length > 1) return `${t('rf.summary_count', { count: paired.length })} · ${sync}`;
    const [remote] = paired;
    const battery = batteryReport(remote!);
    return [
      remote!.model_name ?? t('rf.unknown_remote'),
      battery && formatNumber(battery.percent / 100, { style: 'percent' }),
      sync,
    ]
      .filter(Boolean)
      .join(' · ');
  });
  const statusLines: Record<string, string | undefined> = $derived({
    users: usersStatus,
    remotes: remotesStatus,
  });
</script>

<ScreenTitle title={t('nav.settings')} />
<ListGroup label={t('nav.settings')}>
  {#each sections as section (section.id)}
    <ListRow
      title={t(section.titleKey)}
      subtitle={statusLines[section.id]}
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
