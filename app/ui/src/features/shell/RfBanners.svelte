<script lang="ts">
  import Banner from '../../lib/components/Banner.svelte';
  import Progress from '../../lib/components/Progress.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import { pushRemoteConfig, type RfHttp } from '../../lib/services/rf';
  import { otaView, pendingPushTarget } from '../../lib/services/rf-status';
  import { errorMessage } from '../../lib/util/errors';
  import { pendingChanges } from './pending-changes';

  /**
   * The two standing conditions of the RF remotes over every screen (docs/UI_INVENTORY.md 2.2.05
   * and 2.2.06): settings waiting for a push, and a remote receiving its firmware. Both follow the
   * `rf_status` events, so they stay right after a reconnect or a reload (the snapshot has it).
   */
  interface Props {
    hub: Pick<HubStore, 'connection' | 'rfStatus'>;
    /** Pushing is a settings change: admins only (docs/UI_DESIGN.md 10.3). */
    canPush: boolean;
    /** The current screen has unsaved changes for the remotes: a push now would leave them out. */
    unsaved?: boolean;
    hidePending?: boolean;
    http?: RfHttp;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    hub,
    canPush,
    hidePending = false,
    unsaved = false,
    http = appHubHttp,
    snackbar = appSnackbar(),
  }: Props = $props();

  // While the Hub is out of reach its state is not known: the connection banner says so.
  const status = $derived(hub.connection === 'connected' ? hub.rfStatus : null);
  const pending = $derived(pendingPushTarget(status));
  const changes = $derived(pendingChanges(status));
  const ota = $derived(otaView(status));
  const updating = $derived(ota.phase === 'preparing' || ota.phase === 'sending');
  let pushing = $state(false);

  async function push(): Promise<void> {
    if (pushing) return;
    pushing = true;
    try {
      await pushRemoteConfig(http);
      snackbar.show(t('rf.pushed'));
    } catch (error) {
      showFailure(snackbar, t('rf.failed', { error: errorMessage(error) }));
    } finally {
      pushing = false;
    }
  }
</script>

{#if updating}
  <div class="ota">
    <Banner
      message={ota.phase === 'sending'
        ? t('rf.banner_ota', { slot: ota.slot, percent: ota.percent })
        : t('rf.banner_ota_preparing', { slot: ota.slot })}
    />
    {#if ota.phase === 'sending'}
      <Progress
        label={t('rf.update_progress', { slot: ota.slot })}
        variant="stepped"
        value={ota.sentChunks}
        max={Math.max(1, ota.totalChunks)}
      />
    {:else}
      <Progress label={t('rf.update_progress', { slot: ota.slot })} />
    {/if}
  </div>
{/if}

<!-- The Hub refuses a push during an update: the update banner says why there is none. -->
{#if pending !== null && !updating && !hidePending}
  <div class="pending">
    <Banner
      tone="warning"
      message={changes
        ? t('rf.banner_changes', { changes: changes.summary })
        : pending
          ? t('rf.banner_pending_slot', { slot: pending })
          : t('rf.banner_pending')}
      action={canPush && !unsaved
        ? { label: t('rf.banner_push'), onclick: () => void push() }
        : undefined}
    />
    {#if canPush && unsaved}
      <p class="hint">{t('rf.push_save_first')}</p>
    {/if}
    <!-- What the strip leaves out; without a list, the text of the Hub, in English
         (docs/UI_DESIGN.md 10.3). -->
    {#if changes}
      {#if changes.all.length}
        <details>
          <summary>{t('rf.pending_details')}</summary>
          <ul>
            {#each changes.all as change, index (index)}<li>{change}</li>{/each}
          </ul>
        </details>
      {/if}
    {:else if status?.sync_pending_diff}
      <details>
        <summary>{t('rf.pending_details')}</summary>
        <p lang="en">{status.sync_pending_diff}</p>
      </details>
    {/if}
  </div>
{/if}

<style>
  .ota,
  .pending {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .hint,
  details {
    padding-inline: var(--space-4);
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .hint {
    margin: 0;
  }

  summary {
    cursor: pointer;
  }

  details ul {
    margin: var(--space-1) 0 0;
    padding-inline-start: var(--space-4);
    overflow-wrap: anywhere;
  }

  details p {
    margin: var(--space-1) 0 0;
    white-space: pre-line;
  }
</style>
