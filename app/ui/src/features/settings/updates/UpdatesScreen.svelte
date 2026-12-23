<script lang="ts">
  import hubIcon from '@phosphor-icons/core/assets/regular/hard-drive.svg?raw';
  import pluginIcon from '@phosphor-icons/core/assets/regular/puzzle-piece.svg?raw';
  import { onMount, untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import { formatList, t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { remoteIcon } from '../../../lib/icons/remote';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { otaView } from '../../../lib/services/rf-status';
  import { isValidToken } from '../../../lib/services/update';
  import { appHubUpdate, type HubUpdate } from '../../update/hub-update.svelte';
  import { rolledBackLostSettings, rolledBackMessage, rolledBackReason } from '../../update/offer';
  import type { RemoteItem, UpdateItem } from '../../update/updates-plan';
  import { appUpdates, type Updates } from '../../update/updates.svelte';
  import { remoteName } from '../remotes/slot-summary';
  import { devBuildLine, hubIdleMessage, hubMessage } from './hub-state';
  import SourceSection from './SourceSection.svelte';
  import UpdateItemRow from './UpdateItemRow.svelte';
  import UpdateSection from './UpdateSection.svelte';
  import VersionsSection from './VersionsSection.svelte';

  /**
   * Settings, Updates (docs/UI_DESIGN.md 7.6, 10.2): every update in one place and in order, the
   * Hub, then the remotes, then the plugins, each on one line, with "Update all"; beside them the
   * Hub's channel, its update source and the versions.
   */
  interface Props {
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    hub?: Pick<HubStore, 'rfStatus' | 'snapshot'>;
    update?: HubUpdate;
    updates?: Updates;
  }

  let {
    http = appHubHttp,
    hub = getHub(),
    update = appHubUpdate(),
    updates = appUpdates(),
  }: Props = $props();

  const icons = {
    hub: phosphorPaths(hubIcon),
    remote: remoteIcon.regular,
    plugin: phosphorPaths(pluginIcon),
  };

  let token = $state('');
  let sourcePending = $state(false);
  let checking = $state(false);
  let confirmAll = $state(false);
  let confirmRemote = $state<RemoteItem | null>(null);

  const groups = $derived(updates.groups);
  const run = $derived(updates.run);
  const ota = $derived(otaView(updates.rf));
  const hubName = $derived(hub.snapshot?.hub.hub_name ?? t('settings.hub'));
  const busy = $derived(run !== null || update.following);
  const tokenOk = $derived(isValidToken(token.trim()));
  const stopped = $derived(
    run ? null : Object.values(updates.finished).find(({ result }) => result.kind === 'failed'),
  );

  onMount(() => void updates.load());

  // A run kept over the reload after the Hub's update carries on once everything it plans from
  // is read: the Hub's state, the remotes', and the plugins' (or their catalog's failure).
  let resumed = false;
  $effect(() => {
    const known = update.status && updates.rf && (updates.plugins || updates.catalogError);
    if (resumed || !known) return;
    resumed = true;
    untrack(() => void updates.resume());
  });

  function nameOf(item: UpdateItem): string {
    if (item.kind === 'hub') return hubName;
    if (item.kind === 'remote') return remoteName(item.slot);
    return item.entry.name ?? item.entry.id;
  }

  async function check(): Promise<void> {
    checking = true;
    try {
      const [result] = await Promise.all([update.check(token.trim()), updates.load(true)]);
      appSnackbar().show(
        result.update_available
          ? t('update.found', { version: result.remote_version.replace(/^v/, '') })
          : t('update.none_found'),
      );
    } catch (error) {
      appSnackbar().show(t('update.check_failed', { error: hubMessage(error) }));
    } finally {
      checking = false;
    }
  }

  function updateOne(item: UpdateItem): void {
    if (item.kind === 'hub') update.askInstall(token.trim());
    else if (item.kind === 'remote') confirmRemote = item;
    else void updates.updateOne(item);
  }

  // "The Hub, 2 remotes and 1 plugin, in this order."
  const summary = $derived.by(() => {
    const count = (kind: UpdateItem['kind']) =>
      updates.steps.filter((step) => step.kind === kind).length;
    const parts = [
      count('hub') > 0 && t('updates.part_hub'),
      count('remote') > 0 && t('updates.part_remotes', { count: count('remote') }),
      count('plugin') > 0 && t('updates.part_plugins', { count: count('plugin') }),
    ].filter((part): part is string => Boolean(part));
    return t('updates.summary', { list: formatList(parts) });
  });
</script>

{#snippet rows(items: UpdateItem[])}
  {#each items as item (item.key)}
    <UpdateItemRow
      {item}
      iconPaths={icons[item.kind]}
      {hubName}
      progress={updates.progress(item.key)}
      {ota}
      {busy}
      onupdate={() => updateOne(item)}
    />
  {/each}
{/snippet}

<div class="columns">
  <div>
    {#if update.rolledBack}
      <section class="hero rolled-back" aria-labelledby="updates-rolled-back">
        <h2 id="updates-rolled-back">{rolledBackMessage(update.rolledBack)}</h2>
        <p>{rolledBackReason(update.rolledBack)}</p>
        {#if rolledBackLostSettings(update.rolledBack)}
          <p>{t('update.rolled_back_lost')}</p>
        {/if}
      </section>
    {/if}

    <section class="hero" aria-labelledby="updates-run">
      {#if run}
        <h2 id="updates-run">{t('updates.running')}</h2>
        <Progress
          label={t('updates.running')}
          variant="stepped"
          value={run.index}
          max={run.keys.length}
        />
        <p>
          {t('updates.step', { index: run.index + 1, count: run.keys.length })}
          {t('updates.can_leave')}
        </p>
        <div class="actions">
          <Button variant="tonal" disabled={run.stopping} onclick={() => updates.stopAfterStep()}>
            {t('updates.stop_after')}
          </Button>
        </div>
      {:else}
        <h2 id="updates-run">
          {stopped ? t('updates.stopped', { name: nameOf(stopped.item) }) : t('updates.in_order')}
        </h2>
        <p>
          {stopped
            ? stopped.result.kind === 'failed' && stopped.result.message
            : updates.steps.length
              ? summary
              : t(update.rolledBack ? 'updates.nothing_new' : 'updates.nothing')}
        </p>
        <div class="actions">
          <Button
            variant="text"
            loading={checking}
            disabled={sourcePending || !tokenOk || busy}
            onclick={() => void check()}
          >
            {t('update.check')}
          </Button>
          <Button
            disabled={updates.steps.length === 0 || busy || !tokenOk}
            onclick={() => (confirmAll = true)}
          >
            {t(stopped ? 'updates.carry_on' : 'updates.update_all')}
          </Button>
        </div>
      {/if}
    </section>

    <SectionLabel label={t('updates.group_hub')} id="updates-hub" />
    <ListGroup labelledby="updates-hub">
      {#if groups.hub.length}
        {@render rows(groups.hub)}
      {:else}
        <ListRow
          title={hubName}
          subtitle={[devBuildLine(update.status), hubIdleMessage(update.status)]
            .filter(Boolean)
            .join(' · ')}
          value={update.status?.current_version ?? ''}
        />
      {/if}
    </ListGroup>

    <SectionLabel label={t('updates.group_remotes')} id="updates-remotes" />
    {#if updates.hubPending && groups.remote.length}
      <p class="lock">{t('updates.remotes_wait')}</p>
    {/if}
    <ListGroup labelledby="updates-remotes">
      {#if groups.remote.length}
        {@render rows(groups.remote)}
      {:else}
        <ListRow title={t('updates.remotes_current')} />
      {/if}
    </ListGroup>

    <SectionLabel label={t('updates.group_plugins')} id="updates-plugins" />
    {#if updates.hubPending && groups.plugin.length}
      <p class="lock">{t('updates.plugins_wait')}</p>
    {/if}
    <ListGroup labelledby="updates-plugins">
      {#if groups.plugin.length}
        {@render rows(groups.plugin)}
      {:else if updates.catalogError}
        <ListRow title={t('plugins.market_failed', { error: updates.catalogError })}>
          {#snippet trailing()}
            <Button size="small" variant="tonal" onclick={() => void updates.load(true)}>
              {t('actions.retry')}
            </Button>
          {/snippet}
        </ListRow>
      {:else if updates.plugins === null}
        <ListRow title={t('plugins.market_loading')} />
      {:else}
        <ListRow title={t('updates.plugins_current')} />
      {/if}
    </ListGroup>
  </div>

  <div>
    <UpdateSection {update} {http} bind:token />
    <SourceSection {http} bind:pending={sourcePending} />
    <VersionsSection status={update.status} rf={hub.rfStatus} />
    <SectionLabel label={t('updates.more')} id="updates-more" />
    <ListGroup labelledby="updates-more">
      <ListRow
        title={t('revert.title')}
        subtitle={t('settings.system')}
        href="#/settings/system"
        chevron
      />
    </ListGroup>
  </div>
</div>

<Dialog
  open={confirmAll}
  title={t('updates.confirm_all_title')}
  message={[
    summary,
    updates.steps.some((step) => step.kind === 'hub') && t('updates.confirm_all_hub'),
    updates.steps.some((step) => step.kind === 'remote') && t('updates.confirm_all_remotes'),
  ]
    .filter(Boolean)
    .join(' ')}
  confirmLabel={t('updates.update_all')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => {
    confirmAll = false;
    void updates.updateAll(token.trim());
  }}
  oncancel={() => (confirmAll = false)}
/>

<Dialog
  open={confirmRemote !== null}
  title={t('rf.update_title', { name: confirmRemote ? remoteName(confirmRemote.slot) : '' })}
  message={t('rf.update_message')}
  confirmLabel={t('rf.update_start')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => {
    const item = confirmRemote;
    confirmRemote = null;
    if (item) void updates.updateOne(item);
  }}
  oncancel={() => (confirmRemote = null)}
/>

<style>
  .columns {
    display: grid;
    gap: var(--space-5);
  }

  @media (min-width: 840px) {
    .columns {
      grid-template-columns: minmax(0, 5fr) minmax(0, 4fr);
      align-items: start;
    }
  }

  .hero {
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .rolled-back {
    margin-bottom: var(--space-4);
    border-inline-start: 4px solid var(--warning);
  }

  .hero h2 {
    margin: 0 0 var(--space-1);
    font-size: var(--size-card-title);
    font-weight: 500;
  }

  .hero p,
  .lock {
    margin: var(--space-2) 0 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    line-height: 1.4;
  }

  .lock {
    margin: 0 0 var(--space-2);
    padding: var(--space-3) var(--space-4);
    border-radius: var(--radius-key);
    background: var(--key);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
    margin-top: var(--space-3);
  }
</style>
