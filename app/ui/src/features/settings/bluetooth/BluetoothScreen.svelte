<script lang="ts">
  import { onMount, untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp, appInventory } from '../../../lib/services/app-hub';
  import {
    cancelBtPin,
    connectBtHost,
    disconnectBtHost,
    forgetBtHost,
    getBtStatus,
    linkBtDevice,
    sendBtPin,
    startBtPairing,
    stopBtPairing,
    type BluetoothHttp,
  } from '../../../lib/services/bluetooth';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import type { BtHost, BtPage, BtPairingRequest, BtStatus } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { BtLog } from './bt-log.svelte';
  import { hasAddress, linkState } from './bt-model';
  import BtHostCard from './BtHostCard.svelte';
  import BtLogView from './BtLogView.svelte';
  import BtPairingForm from './BtPairingForm.svelte';
  import BtPinSheet from './BtPinSheet.svelte';
  import BtServiceBanner from './BtServiceBanner.svelte';

  /**
   * Settings, Bluetooth (docs/UI_DESIGN.md 7.6, docs/UI_INVENTORY.md 8): `hub_btstack`'s state,
   * pairing mode with its PIN, the paired hosts and a diagnostics log. The status follows the
   * `bt_status` events (10.11) and is read again after each action.
   */
  interface Props {
    http?: BluetoothHttp;
    hub?: Pick<HubStore, 'btStatus'>;
    inventory?: Pick<InventoryStore, 'devices' | 'follow' | 'load'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    log?: BtLog;
  }

  let {
    http = appHubHttp,
    hub = getHub(),
    inventory = appInventory(),
    snackbar = appSnackbar(),
    log = new BtLog(),
  }: Props = $props();

  let status = $state.raw<BtStatus | null>(null);
  let forgetting = $state<BtHost | null>(null);
  /** The PIN request was answered here: the sheet stays closed until the Hub's next request. */
  let pinAnswered = $state(false);
  let reads = 0;

  const devices = $derived(inventory.devices ?? []);
  const running = $derived(status?.running === true);
  const host = $derived(status?.host);
  const link = $derived(linkState(status));
  const remote = $derived(status?.remote);
  const remoteAddr = $derived(remote?.addr);
  const pin = $derived(status?.pin);

  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();

  function show(next: BtStatus): void {
    status = next;
    log.follow(next);
  }

  // Every pushed status is newer than what the page read before it, or is still reading.
  $effect(() => {
    const pushed = hub.btStatus;
    if (!pushed) return;
    untrack(() => {
      reads += 1;
      show(pushed);
    });
  });

  $effect(() => {
    if (pin?.state !== 'waiting') pinAnswered = false;
  });

  /** Reads the status; only Refresh says when that fails, the connection banner covers the rest. */
  async function refresh(report = false): Promise<void> {
    const read = ++reads;
    try {
      const next = await getBtStatus(http);
      if (read === reads) show(next);
    } catch (error) {
      if (report && read === reads) fail(error);
    }
  }

  function fail(error: unknown): void {
    const message = errorMessage(error);
    log.add({ key: 'bt.failed', params: { error: message } });
    snackbar.show(t('bt.failed', { error: message }), { duration: 8000 });
  }

  /** Runs one Bluetooth call, says what it did, then reads the status the call changed. */
  async function act(call: () => Promise<unknown>, done?: string): Promise<void> {
    try {
      await call();
      if (done) snackbar.show(done);
    } catch (error) {
      fail(error);
    }
    await refresh();
  }

  const hostName = (target: BtHost) => target.name || target.addr;
  const deviceName = (id: string) => devices.find((device) => device.id === id)?.name ?? id;

  function startPairing(request: BtPairingRequest): void {
    const done =
      request.profile === 'ps3'
        ? undefined
        : t('bt.pairing_started', { name: request.name, device: deviceName(request.deviceId) });
    void act(() => startBtPairing(http, request), done);
  }

  function connect(target: BtHost, pages?: BtPage[]): void {
    void act(
      () => connectBtHost(http, target.addr, pages),
      pages ? t('bt.pages_saved') : t('bt.connecting', { name: hostName(target) }),
    );
  }

  async function relink(target: BtHost, deviceId: string, previous: string): Promise<void> {
    const name = hostName(target);
    await act(
      async () => {
        if (deviceId) await linkBtDevice(http, deviceId, target.addr);
        if (!previous || previous === deviceId) return;
        try {
          await linkBtDevice(http, previous, '');
        } catch (error) {
          if (!deviceId) throw error;
          // The new link is stored: say that both devices now go to the host.
          throw new Error(
            t('bt.still_linked', {
              device: deviceName(deviceId),
              previous: deviceName(previous),
              name,
              error: errorMessage(error),
            }),
            { cause: error },
          );
        }
      },
      deviceId
        ? t('bt.linked', { device: deviceName(deviceId), name })
        : t('bt.unlinked', { device: deviceName(previous), name }),
    );
    // Also after a failure: one of the two links may be stored.
    await inventory.load();
  }

  async function forget(): Promise<void> {
    const target = forgetting!;
    forgetting = null;
    await act(() => forgetBtHost(http, target.addr), t('bt.forgotten', { name: hostName(target) }));
    await inventory.load();
  }

  function answerPin(call: () => Promise<unknown>, done?: string): void {
    pinAnswered = true;
    void act(call, done);
  }

  onMount(() => void refresh());
</script>

<BtServiceBanner {http} {snackbar} running={status?.running} />
{#if pin?.state === 'required'}
  <Banner
    tone="warning"
    message={t(pin.reason === 'wrong_pin' ? 'bt.pin_wrong' : 'bt.pin_required', {
      name: pin.name || pin.addr,
    })}
  />
{/if}

<SectionLabel label={t('bt.status')} id="bt-status" />
<ListGroup labelledby="bt-status">
  <ListRow
    title={t('bt.service')}
    subtitle={status?.backend
      ? t('bt.service_detail', { backend: status.backend, pid: status.pid ?? '–' })
      : undefined}
    value={status ? t(running ? 'bt.running' : 'bt.stopped') : undefined}
  />
  <ListRow
    title={t('bt.connected_host')}
    subtitle={host?.connected ? host.addr : undefined}
    value={host?.connected ? hostName(host) : t('bt.none')}
  />
  <ListRow title={t('bt.keyboard_link')} value={t(`bt.link_${link}`)} />
  <ListRow
    title={t('bt.ble_remote')}
    subtitle={hasAddress(remoteAddr) ? remoteAddr : t('bt.ble_remote_model')}
    value={t(remote?.connected ? 'bt.link_connected' : 'bt.link_disconnected')}
    href="#/settings/remotes/b25"
    chevron
  />
</ListGroup>
<div class="actions">
  <Button variant="tonal" size="small" onclick={() => void refresh(true)}>{t('bt.refresh')}</Button>
  <Button
    variant="outlined"
    size="small"
    disabled={!status?.connected}
    onclick={() => void act(() => disconnectBtHost(http), t('bt.disconnected_all'))}
  >
    {t('bt.disconnect_all')}
  </Button>
</div>

<SectionLabel label={t('bt.pairing')} id="bt-pairing" />
<BtPairingForm
  labelledby="bt-pairing"
  {devices}
  pairing={status?.pairing === true}
  disabled={!running}
  onstart={startPairing}
  onstop={() => void act(() => stopBtPairing(http), t('bt.pairing_stopped'))}
/>

<SectionLabel label={t('bt.hosts')} />
{#if status?.hosts.length}
  <div class="hosts">
    {#each status.hosts as each (each.addr)}
      <BtHostCard
        host={each}
        {devices}
        isDefault={host?.addr === each.addr}
        onconnect={(pages) => connect(each, pages)}
        ondisconnect={() =>
          void act(
            () => disconnectBtHost(http, each.addr),
            t('bt.disconnected', { name: hostName(each) }),
          )}
        onlink={(deviceId, previous) => void relink(each, deviceId, previous)}
        onforget={() => (forgetting = each)}
      />
    {/each}
  </div>
{:else if status}
  <EmptyState message={t('bt.no_hosts')} />
{/if}

<BtLogView entries={log.entries} onclear={() => log.clear()} />

<BtPinSheet
  open={pin?.state === 'waiting' && !pinAnswered}
  name={pin?.name || pin?.addr || ''}
  onsend={(code) => answerPin(() => sendBtPin(http, code), t('bt.pin_sent'))}
  oncancel={() => answerPin(() => cancelBtPin(http))}
/>

{#if forgetting}
  <Dialog
    open
    title={t('bt.forget_title', { name: hostName(forgetting) })}
    message={t('bt.forget_message', { name: hostName(forgetting) })}
    confirmLabel={t('bt.forget')}
    cancelLabel={t('actions.cancel')}
    destructive
    onconfirm={() => void forget()}
    oncancel={() => (forgetting = null)}
  />
{/if}

<style>
  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
    margin-block: var(--space-3) var(--space-5);
  }

  .hosts {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
</style>
