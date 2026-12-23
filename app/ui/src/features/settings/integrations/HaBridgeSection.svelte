<script lang="ts">
  import { onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import { copyText } from '../../../lib/components/clipboard';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import StatusDot from '../../../lib/components/StatusDot.svelte';
  import { formatDate, formatNumber, t } from '../../../lib/i18n/index.svelte';
  import {
    forgetHaBridge,
    getHaBridge,
    type HaBridgeStatus,
  } from '../../../lib/services/ha-bridge';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { HubStore } from '../../../lib/services/hub.svelte';
  import type { SessionStore } from '../../../lib/services/session.svelte';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Home Assistant bridge status and Forget instance (docs/API.md 12.6, docs/UI_INVENTORY.md
   * 16.27): follows `ha_bridge` events and the snapshot with no polling, reading
   * `GET /api/ha-bridge` once only when the snapshot did not carry it yet.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    hub: Pick<HubStore, 'haBridge'>;
    session: Pick<SessionStore, 'role'>;
  }

  let { http, hub, session }: Props = $props();

  let fetched = $state.raw<HaBridgeStatus | null>(null);
  let loadError = $state('');
  let confirming = $state(false);
  let forgetting = $state(false);
  let alive = true;

  // Live snapshot/event state takes precedence over the one-shot REST fallback.
  const bridge = $derived<HaBridgeStatus | null>(hub.haBridge ?? fetched);
  const isAdmin = $derived(session.role === 'admin');
  const hasInstance = $derived(Boolean(bridge?.instance));
  const canForget = $derived(isAdmin && hasInstance);
  const stateTone = $derived(bridge?.connected ? 'live' : hasInstance ? 'attention' : 'inactive');
  const stateLabel = $derived(
    t(bridge?.connected ? 'ha_bridge.connected' : 'ha_bridge.disconnected'),
  );
  // The app has no display time zone setting; Hub's time zone setting is for its system clock.
  const sinceText = $derived.by(() => {
    if (!bridge || bridge.since === null) return undefined;
    const time = formatDate(bridge.since * 1000, { dateStyle: 'medium', timeStyle: 'short' });
    return t(bridge.connected ? 'ha_bridge.connected_since' : 'ha_bridge.left_at', { time });
  });
  const devicesCountText = $derived(
    bridge ? t('ha_bridge.devices_count', { count: bridge.devices }) : '',
  );
  const notExportedText = $derived(
    bridge && bridge.notExported > 0
      ? t('ha_bridge.not_exported', { count: bridge.notExported })
      : undefined,
  );

  async function load(): Promise<void> {
    loadError = '';
    try {
      const status = await getHaBridge(http);
      if (alive) fetched = status;
    } catch (error) {
      if (alive) loadError = errorMessage(error);
    }
  }

  onMount(() => {
    if (!hub.haBridge) void load();
    return () => {
      alive = false;
    };
  });

  async function copyId(): Promise<void> {
    const id = bridge?.instance;
    if (!id) return;
    const copied = await copyText(id);
    appSnackbar().show(t(copied ? 'ha.copied' : 'ha.copy_failed'));
  }

  async function forget(): Promise<void> {
    if (forgetting) return;
    confirming = false;
    forgetting = true;
    try {
      // Do not fake the cleared state locally: the Hub emits `ha_bridge` with `instance: null`.
      const reply = await forgetHaBridge(http);
      appSnackbar().show(
        t('ha_bridge.forgotten', {
          removed: formatNumber(reply.removed),
          kept: formatNumber(reply.kept),
        }),
      );
    } catch (error) {
      appSnackbar().show(t('ha_bridge.forget_failed', { error: errorMessage(error) }));
    } finally {
      forgetting = false;
    }
  }
</script>

<SectionLabel label={t('ha_bridge.title')} id="ha-bridge-label" />
{#if !bridge}
  {#if loadError}
    <Banner
      tone="error"
      message={t('ha_bridge.load_failed', { error: loadError })}
      action={{ label: t('actions.retry'), onclick: () => void load() }}
    />
  {:else}
    <p class="note" role="status">{t('app.loading')}</p>
  {/if}
{:else}
  <ListGroup labelledby="ha-bridge-label">
    <ListRow title={t('ha_bridge.state')} subtitle={sinceText}>
      {#snippet trailing()}<StatusDot label={stateLabel} tone={stateTone} />{/snippet}
    </ListRow>
    {#if bridge.instance}
      <ListRow
        title={t('ha_bridge.instance')}
        subtitle={bridge.instance}
        value={bridge.name || undefined}
      >
        {#snippet trailing()}
          <Button
            size="small"
            variant="tonal"
            aria-label={t('ha_bridge.copy_id')}
            onclick={() => void copyId()}
          >
            {t('ha.copy')}
          </Button>
        {/snippet}
      </ListRow>
    {:else}
      <ListRow title={t('ha_bridge.instance')} value={t('ha_bridge.none_linked')} />
    {/if}
    <ListRow title={t('ha_bridge.devices')} subtitle={notExportedText} value={devicesCountText} />
  </ListGroup>
  {#if !hasInstance}
    <p class="hint">{t('ha_bridge.link_hint')}</p>
  {/if}
  {#if canForget}
    <div class="actions">
      <Button
        variant="tonal"
        disabled={forgetting}
        loading={forgetting}
        onclick={() => (confirming = true)}
      >
        {t('ha_bridge.forget')}
      </Button>
    </div>
  {/if}
{/if}

<Dialog
  open={confirming}
  destructive
  title={t('ha_bridge.forget_title')}
  message={t('ha_bridge.forget_message')}
  confirmLabel={t('ha_bridge.forget')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void forget()}
  oncancel={() => (confirming = false)}
/>

<style>
  .actions {
    margin-top: var(--space-3);
  }

  .hint {
    margin: var(--space-2) 0 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.4;
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }
</style>
