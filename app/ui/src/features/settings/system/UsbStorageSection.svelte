<script lang="ts">
  import { onDestroy, onMount } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { HubError, hubUnreachable, type HubHttpClient } from '../../../lib/services/http';
  import { getUsbStorage, usbStorageAction } from '../../../lib/services/system';
  import type { UsbDisk, UsbStorageStatus } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { appHubUpdate, type HubUpdate } from '../../update/hub-update.svelte';
  import { formatMegabytes } from './format';

  /**
   * The Hub's data, icons and plugins on a USB stick (docs/UI_INVENTORY.md 16.21, docs/API.md 1.5):
   * where they are, a scan for sticks, the set-up that erases one and moves the data onto it, and
   * the way back to the flash. Each action runs on the Hub; the section follows it until it ends.
   * A Hub without the route (the stock kernel) shows nothing.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    update?: Pick<HubUpdate, 'askInstall' | 'following'>;
    /** Polling interval while an action runs. */
    pollMs?: number;
  }

  let { http, update = appHubUpdate(), pollMs = 2000 }: Props = $props();

  /**
   * How long an unanswered read counts as the Hub busy with an action, not as a failure: a set-up
   * copies the whole data partition, stops the Hub's services and reboots it.
   */
  const FOLLOW_MS = 10 * 60_000;

  type Asking = { action: 'scan' } | { action: 'disable' } | { action: 'setup'; disk: UsbDisk };

  let status = $state.raw<UsbStorageStatus | null>(null);
  let missing = $state(false);
  let loadFailure = $state('');
  let actionFailure = $state('');
  let asking = $state<Asking | null>(null);
  let acting = $state(false);
  let timer: ReturnType<typeof setTimeout> | undefined;
  let destroyed = false;
  /** Each read takes a number: an answer older than the last read is dropped. */
  let reads = 0;
  /** Until when the Hub is following an action: a read it leaves unanswered is read again. */
  let followUntil = 0;

  async function load(): Promise<void> {
    clearTimeout(timer);
    const read = ++reads;
    try {
      const next = await getUsbStorage(http);
      if (read !== reads) return;
      status = next;
      loadFailure = '';
      followUntil = next.busy ? Date.now() + FOLLOW_MS : 0;
    } catch (error) {
      if (read !== reads) return;
      if (hubUnreachable(error) && Date.now() < followUntil) {
        readLater();
        return;
      }
      missing = error instanceof HubError && error.status === 404;
      loadFailure = missing ? '' : t('usb.load_failed', { error: errorMessage(error) });
      return;
    }
    if (status.busy) readLater();
  }

  function readLater(): void {
    if (!destroyed) timer = setTimeout(() => void load(), pollMs);
  }

  async function act(): Promise<void> {
    const request = asking;
    asking = null;
    if (!request) return;
    acting = true;
    actionFailure = '';
    try {
      await usbStorageAction(
        http,
        request.action === 'setup'
          ? { action: 'setup', device: request.disk.device }
          : { action: request.action },
      );
      followUntil = Date.now() + FOLLOW_MS;
    } catch (error) {
      actionFailure = t('usb.action_failed', { error: errorMessage(error) });
    }
    acting = false;
    await load();
  }

  onMount(() => void load());
  onDestroy(() => {
    destroyed = true;
    clearTimeout(timer);
  });

  const size = (kb: number | undefined) => formatMegabytes(kb ?? 0);

  const where = $derived.by(() => {
    if (!status) return '';
    if (status.busy) return t('usb.busy');
    if (status.mode === 'usb') {
      return t('usb.on_stick', {
        device: status.device ?? '',
        free: size(status.free_kb),
        total: size(status.total_kb),
      });
    }
    return t(status.mode === 'usb-missing' ? 'usb.stick_missing' : 'usb.on_flash');
  });

  const notes = $derived.by(() => {
    if (!status || status.busy) return [];
    const flash = status.mode === 'flash';
    return [
      ...(flash && status.disks.length === 0 ? [t('usb.scan_note')] : []),
      ...(flash && status.package === 'missing' ? [t('usb.drivers_missing')] : []),
      ...(status.update_required
        ? [t('kpkg.update_required')]
        : status.failed && status.message
          ? [t('kpkg.failed', { message: status.message })]
          : []),
    ];
  });

  const dialog = $derived.by(() => {
    switch (asking?.action) {
      case 'setup': {
        const disk = { device: asking.disk.device, size: size(asking.disk.size_kb) };
        return {
          title: t('usb.setup_title', disk),
          message: t('usb.setup_message'),
          confirm: t('usb.setup'),
          destructive: true,
        };
      }
      case 'disable':
        return {
          title: t('usb.disable_title'),
          message: t('usb.disable_message'),
          confirm: t('usb.disable'),
          destructive: false,
        };
      default:
        return {
          title: t('usb.scan_title'),
          message: t('usb.scan_message'),
          confirm: t('usb.scan'),
          destructive: false,
        };
    }
  });

  const idle = $derived(status !== null && !status.busy && !acting);
</script>

{#if !missing}
  <SectionLabel label={t('usb.title')} id="usb-label" />
  {#each [loadFailure, actionFailure].filter(Boolean) as failure (failure)}
    <p class="error" role="alert">{failure}</p>
  {/each}
  {#if status}
    <ListGroup labelledby="usb-label">
      <ListRow title={t('usb.data_on')} subtitle={where}>
        {#snippet trailing()}
          {#if status!.mode === 'flash'}
            <Button
              size="small"
              variant="tonal"
              disabled={!idle}
              onclick={() => (asking = { action: 'scan' })}
            >
              {t('usb.scan')}
            </Button>
          {:else}
            <Button
              size="small"
              variant="tonal"
              disabled={!idle}
              onclick={() => (asking = { action: 'disable' })}
            >
              {t('usb.disable')}
            </Button>
          {/if}
        {/snippet}
      </ListRow>
      {#if status.mode === 'flash'}
        {#each status.disks as disk (disk.device)}
          <ListRow title={disk.device} subtitle={size(disk.size_kb)}>
            {#snippet trailing()}
              <Button
                size="small"
                variant="tonal"
                disabled={!idle}
                onclick={() => (asking = { action: 'setup', disk })}
              >
                {t('usb.setup')}
              </Button>
            {/snippet}
          </ListRow>
        {/each}
      {/if}
    </ListGroup>
    {#each notes as note (note)}<p class="note">{note}</p>{/each}
    {#if status.update_required && !status.busy}
      <div class="actions">
        <Button variant="tonal" disabled={update.following} onclick={() => update.askInstall()}>
          {t('kpkg.update')}
        </Button>
      </div>
    {/if}
  {/if}

  <Dialog
    open={asking !== null}
    destructive={dialog.destructive}
    title={dialog.title}
    message={dialog.message}
    confirmLabel={dialog.confirm}
    cancelLabel={t('actions.cancel')}
    onconfirm={() => void act()}
    oncancel={() => (asking = null)}
  />
{/if}

<style>
  .note,
  .error {
    margin: var(--space-2) 0 0;
    font-size: var(--size-label);
  }

  .note {
    color: var(--text-variant);
  }

  .error {
    margin: 0 0 var(--space-2);
    color: var(--error);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    margin-top: var(--space-2);
  }
</style>
