<script lang="ts">
  import { onMount } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import StatusDot from '../../../lib/components/StatusDot.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getServices, setServiceEnabled, type HubService } from '../../../lib/services/system';
  import type { HubServices } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * The RF receiver and the Bluetooth stack (docs/UI_INVENTORY.md 16.06): their state, and turning
   * them on or off after a confirmation that says what stops.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    /** The pause between the reads of a service that is starting. */
    retryMs?: number;
    /** Hide a service row when the platform reports the hardware is absent. */
    showRf?: boolean;
    showBt?: boolean;
  }

  let { http, retryMs = 1000, showRf = true, showBt = true }: Props = $props();

  /** Bluetooth starts within about 5 s (docs/API.md 1.6): the reads that wait for it. */
  const STARTING_READS = 6;

  let services = $state<HubServices | null>(null);
  let failed = $state(false);
  let asking = $state<{ service: HubService; enable: boolean } | null>(null);
  let busy = $state(false);

  async function load(): Promise<void> {
    try {
      services = await getServices(http);
      failed = false;
    } catch {
      failed = true;
    }
  }

  let mounted = true;
  onMount(() => {
    void load();
    return () => (mounted = false);
  });

  const visibleServices = $derived([
    ...(showRf ? (['rf'] as const) : []),
    ...(showBt ? (['bt'] as const) : []),
  ]);

  const rows = $derived(
    services
      ? visibleServices.map((service) => {
          const enabled = services![`${service}_enabled`];
          const running = services![`${service}_running`];
          return {
            service,
            enabled,
            tone: !enabled ? 'inactive' : running ? 'live' : 'attention',
            state: t(
              !enabled ? 'services.off' : running ? 'services.running' : 'services.starting',
            ),
          } as const;
        })
      : [],
  );

  async function apply(): Promise<void> {
    const change = asking;
    asking = null;
    if (!change) return;
    busy = true;
    let switched = false;
    try {
      await setServiceEnabled(http, change.service, change.enable);
      switched = true;
    } catch (error) {
      appSnackbar().show(t('services.failed', { error: errorMessage(error) }));
    }
    await load();
    // A service turned on may still be starting: read again until it runs, for a few seconds.
    for (
      let read = 0;
      read < STARTING_READS &&
      mounted &&
      switched &&
      change.enable &&
      !services?.[`${change.service}_running`];
      read += 1
    ) {
      await new Promise((resolve) => setTimeout(resolve, retryMs));
      if (mounted) await load();
    }
    busy = false;
  }
</script>

{#if visibleServices.length > 0}
  <SectionLabel label={t('services.title')} id="services-label" />
  {#if failed}
    <p class="note">{t('services.load_failed')}</p>
  {/if}
  <ListGroup labelledby="services-label">
    {#each rows as row (row.service)}
      <ListRow
        title={t(row.service === 'rf' ? 'services.rf' : 'services.bt')}
        subtitle={row.service === 'rf' ? 'hub_rf' : 'hub_btstack'}
      >
        {#snippet trailing(titleId)}
          <span class="controls">
            <StatusDot tone={row.tone} label={row.state} />
            <Button
              context={titleId}
              size="small"
              variant="tonal"
              disabled={busy}
              onclick={() => (asking = { service: row.service, enable: !row.enabled })}
            >
              {t(row.enabled ? 'services.turn_off' : 'services.turn_on')}
            </Button>
          </span>
        {/snippet}
      </ListRow>
    {/each}
  </ListGroup>

  <Dialog
    open={asking !== null}
    destructive={asking?.enable === false}
    title={t(
      asking?.service === 'bt'
        ? asking.enable
          ? 'services.bt_on_title'
          : 'services.bt_off_title'
        : asking?.enable
          ? 'services.rf_on_title'
          : 'services.rf_off_title',
    )}
    message={t(
      asking?.service === 'bt'
        ? asking.enable
          ? 'services.bt_on_message'
          : 'services.bt_off_message'
        : asking?.enable
          ? 'services.rf_on_message'
          : 'services.rf_off_message',
    )}
    confirmLabel={t(asking?.enable ? 'services.turn_on' : 'services.turn_off')}
    cancelLabel={t('actions.cancel')}
    onconfirm={() => void apply()}
    oncancel={() => (asking = null)}
  />
{/if}

<style>
  .controls {
    display: inline-flex;
    align-items: center;
    gap: var(--space-3);
  }

  .note {
    margin: 0 0 var(--space-2);
    color: var(--error);
    font-size: var(--size-label);
  }
</style>
