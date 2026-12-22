<script lang="ts">
  import { onDestroy, onMount, untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import {
    getRfStatus,
    getServices,
    pairRemote,
    pullRemoteConfig,
    pushRemoteConfig,
    setRfService,
    sleepRemote,
    startRemoteUpdate,
    stopPairing,
    syncRemotes,
    unpairRemote,
    wakeRemote,
    type RfHttp,
  } from '../../../lib/services/rf';
  import type { HubServices, RfStatus } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import {
    hasAddress,
    isRemote,
    otaView,
    rfActionsLocked,
    rfSlots,
    slotKind,
    updateLocked,
  } from '../../../lib/services/rf-status';
  import RfSlotCard, { type SlotAction } from './RfSlotCard.svelte';

  /**
   * Settings, Remotes (docs/UI_DESIGN.md 7.6): the Hub's RF receiver and its six remote slots,
   * with pairing, the RF firmware update and the actions of each remote. The status follows the
   * `rf_status` events; the link counters, which send no event, are read again every few seconds.
   */
  interface Props {
    http?: RfHttp;
    hub?: Pick<HubStore, 'rfStatus' | 'snapshot' | 'configRevisions' | 'staleFiles'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    pollMs?: number;
  }

  let {
    http = appHubHttp,
    hub = getHub(),
    snackbar = appSnackbar(),
    pollMs = 5000,
  }: Props = $props();

  let status = $state<RfStatus | null>(null);
  let services = $state<HubServices | null>(null);
  /** The slot the open pairing window was asked for, while this page knows it. */
  let pairingSlot = $state(0);
  /** The slot whose update was sending, to tell a transfer that stopped without a result. */
  let sendingSlot = $state(0);
  let stoppedSlot = $state(0);
  let confirm = $state<{
    action: 'unpair' | 'unpair_all' | 'pull' | 'update';
    slot: number;
  } | null>(null);
  let reads = 0;
  let timer: ReturnType<typeof setInterval> | undefined;

  const slots = $derived(rfSlots(status));
  const paired = $derived(slots.filter((slot) => slot.active));
  const ota = $derived(otaView(status));
  const locked = $derived(rfActionsLocked(status));
  /** From the download on: the Hub sends no sync during it, and its push worker skips a push. */
  const updating = $derived(updateLocked(status));
  const running = $derived(status?.running === true);
  const hubAddress = $derived(status?.hub_rf_address ?? status?.rf_address);

  // Maps belong to the Hub. A save can precede a push, and screenless remotes
  // never report a new version. The editor owns marking the full file fresh.
  let mapRevision = $state(0);
  function mapState() {
    return {
      revision: hub.configRevisions.remote_map ?? 0,
      mtime: hub.snapshot?.config?.files.remote_map,
      stale: hub.staleFiles.includes('remote_map'),
    };
  }
  let previousMap = untrack(mapState);
  $effect(() => {
    const current = mapState();
    if (
      current.revision !== previousMap.revision ||
      (previousMap.mtime !== undefined && current.mtime !== previousMap.mtime) ||
      (current.stale && !previousMap.stale)
    ) {
      untrack(() => mapRevision++);
    }
    previousMap = current;
  });

  // Every pushed status is newer than what the page read before it, or is reading now. A null
  // after a status is the app leaving that Hub (resetHub): its slots are not the next Hub's.
  let pushedBefore = false;
  $effect(() => {
    const pushed = hub.rfStatus;
    untrack(() => {
      if (!pushed && !pushedBefore) return;
      pushedBefore = pushed !== null;
      reads++;
      status = pushed;
    });
  });

  // RF turned on or off, here or by another client: hub_rf starting or stopping says so.
  $effect(() => {
    void status?.running;
    untrack(() => void readServices());
  });

  $effect(() => {
    const { phase, slot } = ota;
    untrack(() => {
      if (phase === 'sending') {
        sendingSlot = slot;
        stoppedSlot = 0;
      } else if (phase === 'idle' && sendingSlot) {
        // Idle with the update still offered: the transfer stopped. A remote that already reports
        // the new version is offered nothing: the update is done, even if no read caught the
        // "installing" phase in between.
        const offered = slots.find((s) => s.slot === sendingSlot)?.ota_available === true;
        if (offered) stoppedSlot = sendingSlot;
      }
      if (phase !== 'sending') sendingSlot = 0;
    });
  });

  // The chosen slot is forgotten when the window closes, not before it has opened.
  let pairingWasOpen = false;
  $effect(() => {
    const open = status?.pairing_active === true;
    if (pairingWasOpen && !open) pairingSlot = 0;
    pairingWasOpen = open;
  });

  /**
   * Reads the status. Only Refresh says when that fails: the poll and the read after an action
   * stay quiet, the connection banner already says when the Hub is out of reach.
   */
  async function refresh(report = false): Promise<void> {
    const read = ++reads;
    try {
      const next = await getRfStatus(http);
      if (read === reads) status = next;
    } catch (error) {
      if (report && read === reads) fail(error);
    }
  }

  async function readServices(): Promise<void> {
    try {
      services = await getServices(http);
    } catch {
      // An older Hub: the status still tells whether hub_rf runs.
    }
  }

  function fail(error: unknown): void {
    showFailure(snackbar, t('rf.failed', { error: errorMessage(error) }));
  }

  /** Runs one RF call, says what it did, then reads the status the call changed. */
  async function act(call: () => Promise<unknown>, done?: string): Promise<void> {
    try {
      await call();
      if (done) snackbar.show(done);
    } catch (error) {
      fail(error);
    }
    await refresh();
  }

  function onslot(slot: number, action: SlotAction): void {
    switch (action) {
      case 'pair':
        void act(
          async () => {
            await pairRemote(http, slot);
            pairingSlot = slot;
          },
          t('rf.pairing_started', { slot }),
        );
        break;
      case 'wake':
        void act(() => wakeRemote(http, slot), t('rf.woken', { slot }));
        break;
      case 'sleep':
        void act(() => sleepRemote(http, slot), t('rf.slept', { slot }));
        break;
      case 'refresh':
        void refresh(true);
        break;
      default:
        confirm = { action, slot };
    }
  }

  function confirmed(): void {
    const { action, slot } = confirm!;
    confirm = null;
    if (action === 'unpair') void act(() => unpairRemote(http, slot), t('rf.unpaired', { slot }));
    else if (action === 'unpair_all') void act(() => unpairRemote(http, 0), t('rf.unpaired_all'));
    else if (action === 'pull') void act(() => pullRemoteConfig(http, slot), t('rf.pulled'));
    else {
      stoppedSlot = 0;
      void act(() => startRemoteUpdate(http, slot));
    }
  }

  /** Unpair all also unpairs a USB dongle, which is not a remote: each is named apart. */
  function unpairAllMessage(): string {
    const remotes = paired.filter(isRemote).length;
    const dongles = paired.length - remotes;
    return [
      remotes > 0 && t('rf.unpair_all_message', { count: remotes }),
      dongles > 0 && t('rf.unpair_all_dongles', { count: dongles }),
    ]
      .filter(Boolean)
      .join(' ');
  }

  // Said once per phase, not per chunk: the progress bar carries the percentage.
  const announcement = $derived.by(() => {
    const { phase, slot, error } = ota;
    if (phase === 'preparing') return t('rf.banner_ota_preparing', { slot });
    if (phase === 'sending') return t('rf.announce_sending', { slot });
    if (phase === 'installing') return t('rf.announce_installing', { slot });
    if (phase === 'failed') return t('rf.announce_failed', { slot, error });
    return stoppedSlot ? t('rf.announce_stopped', { slot: stoppedSlot }) : '';
  });

  const slotName = (slot: number) => slots[slot - 1]?.model_name ?? t('rf.slot', { slot });

  const dialog = $derived.by(() => {
    if (!confirm) return null;
    const name = slotName(confirm.slot);
    switch (confirm.action) {
      case 'unpair':
        return {
          title: t('rf.unpair_title', { name }),
          message: t('rf.unpair_message'),
          confirmLabel: t('rf.unpair'),
          destructive: true,
        };
      case 'unpair_all':
        return {
          title: t('rf.unpair_all_title'),
          message: unpairAllMessage(),
          confirmLabel: t('rf.unpair_all'),
          destructive: true,
        };
      case 'pull':
        return {
          title: t('rf.pull_title', { slot: confirm.slot }),
          message: t('rf.pull_message'),
          confirmLabel: t('rf.pull'),
          destructive: false,
        };
      case 'update':
        return {
          title: t('rf.update_title', { name }),
          message: t('rf.update_message'),
          confirmLabel: t('rf.update_start'),
          destructive: false,
        };
    }
  });

  onMount(() => {
    void refresh();
    timer = setInterval(() => void refresh(), pollMs);
  });
  onDestroy(() => clearInterval(timer));
</script>

{#if services?.rf_enabled === false}
  <Banner
    tone="warning"
    message={t('rf.service_off')}
    action={{
      label: t('rf.turn_on'),
      onclick: () => void act(() => setRfService(http, true), t('rf.turned_on')).then(readServices),
    }}
  />
{:else if status && !running}
  <Banner tone="warning" message={t('rf.service_stopped')} />
{/if}

<!-- Always in the page, so that each new phase is announced. -->
<p class="announce" aria-live="polite">{announcement}</p>

<SectionLabel label={t('rf.receiver')} id="rf-receiver" />
<ListGroup labelledby="rf-receiver">
  <ListRow title={t('rf.radio_firmware')} value={status?.fw_version ?? t('rf.unknown')} />
  <ListRow title={t('rf.hub_address')} value={hasAddress(hubAddress) ? hubAddress : t('rf.none')} />
  <ListRow
    title={t('rf.pairing')}
    subtitle={status?.pairing_active ? t('rf.pairing_help') : undefined}
    value={status?.pairing_active
      ? pairingSlot
        ? t('rf.pairing_open_slot', { slot: pairingSlot })
        : t('rf.pairing_open')
      : t('rf.pairing_closed')}
  >
    {#snippet trailing()}
      {#if status?.pairing_active}
        <Button size="small" variant="outlined" onclick={() => void act(() => stopPairing(http))}>
          {t('rf.cancel_pairing')}
        </Button>
      {/if}
    {/snippet}
  </ListRow>
  {#if locked}
    <ListRow title={t('rf.locked', { slot: ota.slot })} />
  {/if}
</ListGroup>

<div class="actions">
  <Button variant="tonal" size="small" onclick={() => void refresh(true)}>
    {t('rf.refresh')}
  </Button>
  <Button
    variant="tonal"
    size="small"
    disabled={!running || updating}
    onclick={() => void act(() => syncRemotes(http), t('rf.synced'))}
  >
    {t('rf.sync_now')}
  </Button>
  <Button
    variant="tonal"
    size="small"
    disabled={!running || updating}
    onclick={() => void act(() => pushRemoteConfig(http), t('rf.pushed'))}
  >
    {t('rf.push')}
  </Button>
  <Button
    variant="outlined"
    size="small"
    disabled={!running || locked || paired.length === 0}
    onclick={() => (confirm = { action: 'unpair_all', slot: 0 })}
  >
    {t('rf.unpair_all')}
  </Button>
</div>

<SectionLabel label={t('rf.remotes')} />
<div class="slots">
  {#each slots as slot (slot.slot)}
    <RfSlotCard
      {slot}
      {http}
      {hubAddress}
      {mapRevision}
      hubConfigVersion={status?.hub_config_version}
      hubVersion={hub.snapshot?.hub.version}
      {ota}
      stopped={stoppedSlot === slot.slot && slotKind(slot) === 'screen'}
      locked={locked || !running}
      updateLocked={updating}
      onaction={(action) => onslot(slot.slot, action)}
    />
  {/each}
</div>

{#if dialog}
  <Dialog
    open
    title={dialog.title}
    message={dialog.message}
    confirmLabel={dialog.confirmLabel}
    cancelLabel={t('actions.cancel')}
    destructive={dialog.destructive}
    onconfirm={confirmed}
    oncancel={() => (confirm = null)}
  />
{/if}

<style>
  .announce {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
    margin-block: var(--space-3) var(--space-5);
  }

  .slots {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
</style>
