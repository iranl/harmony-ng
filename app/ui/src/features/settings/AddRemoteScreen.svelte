<script lang="ts">
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import Progress from '../../lib/components/Progress.svelte';
  import RadioGroup from '../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../lib/services/app-hub';
  import { HubError } from '../../lib/services/http';
  import type { BleRemoteStatus, BtStatus, RfStatus } from '../../lib/services/types';
  import {
    activeSlots,
    BLE_PAIR_MS,
    bdAddress,
    bdPhase,
    bleConnected,
    blePhase,
    createAddRemoteApi,
    harmonyPhase,
    hasPs3Host,
    POLL_MS,
    slotLabel,
    type AddRemoteApi,
    type RemoteKind,
  } from './add-remote';

  interface Props {
    /** The Hub calls; tests pass a fake. */
    api?: AddRemoteApi;
    /** Milliseconds now; tests pass a fake clock. */
    clock?: () => number;
  }

  let { api = createAddRemoteApi(appHubHttp), clock = () => Date.now() }: Props = $props();

  type Flow =
    | { kind: 'harmony'; started: number; before: number[] }
    | { kind: 'bd'; started: number; before: string }
    | { kind: 'ble'; started: number; pairAddr: string | null; pairStarted: number };

  let kind = $state<RemoteKind>('harmony');
  let flow = $state<Flow | null>(null);
  let now = $state(0);
  let bt = $state<BtStatus | null>(null);
  let rf = $state<RfStatus | null>(null);
  let ble = $state<BleRemoteStatus | null>(null);
  let error = $state('');
  let busy = $state(false);

  const kinds = $derived([
    { value: 'harmony', label: t('add_remote.harmony'), description: t('add_remote.harmony_desc') },
    { value: 'ble', label: t('add_remote.ble'), description: t('add_remote.ble_desc') },
    { value: 'bd', label: t('add_remote.bd'), description: t('add_remote.bd_desc') },
  ]);

  const elapsed = $derived(flow ? now - flow.started : 0);
  const harmony = $derived(
    flow?.kind === 'harmony' ? harmonyPhase(rf, flow.before, elapsed) : null,
  );
  const bd = $derived(flow?.kind === 'bd' ? bdPhase(bt, flow.before, elapsed) : null);
  const bleScan = $derived(
    flow?.kind === 'ble' && flow.pairAddr === null ? blePhase(ble, elapsed) : null,
  );
  const blePair = $derived.by(() => {
    if (flow?.kind !== 'ble' || flow.pairAddr === null) return null;
    if (bleConnected(ble, flow.pairAddr)) return 'paired' as const;
    return now - flow.pairStarted >= BLE_PAIR_MS ? ('failed' as const) : ('pairing' as const);
  });

  /** True while the Hub still has to answer: the screen polls the status then. */
  const running = $derived(
    harmony?.kind === 'waiting' ||
      bd?.kind === 'searching' ||
      bleScan?.kind === 'scanning' ||
      blePair === 'pairing',
  );

  function message(err: unknown): string {
    const text = err instanceof HubError || err instanceof Error ? err.message : String(err);
    return t('errors.generic', { error: text });
  }

  async function refresh(which: RemoteKind): Promise<void> {
    try {
      if (which === 'harmony') rf = await api.rfStatus();
      else if (which === 'bd') bt = await api.btStatus();
      else ble = await api.bleStatus();
    } catch (err) {
      error = message(err);
    } finally {
      now = clock();
    }
  }

  // The bridge's current remote and whether a PS3 host exists, for the BD Remote page.
  $effect(() => {
    if (kind === 'bd' && bt === null) void refresh('bd');
  });

  $effect(() => {
    if (!running || !flow) return;
    const which = flow.kind;
    const timer = setInterval(() => void refresh(which), POLL_MS);
    return () => clearInterval(timer);
  });

  async function start(action: () => Promise<void>, next: () => Flow): Promise<void> {
    error = '';
    busy = true;
    try {
      const prepared = next();
      await action();
      flow = { ...prepared, started: clock() };
      now = clock();
    } catch (err) {
      error = message(err);
    } finally {
      busy = false;
    }
  }

  async function startHarmony(): Promise<void> {
    await refresh('harmony');
    const before = activeSlots(rf);
    await start(api.startHarmony, () => ({ kind: 'harmony', started: 0, before }));
  }

  async function startBd(): Promise<void> {
    await refresh('bd');
    const before = bdAddress(bt);
    await start(api.startBd, () => ({ kind: 'bd', started: 0, before }));
  }

  async function startBle(): Promise<void> {
    ble = null;
    await start(api.startBleScan, () => ({
      kind: 'ble',
      started: 0,
      pairAddr: null,
      pairStarted: 0,
    }));
  }

  async function pairBle(addr: string): Promise<void> {
    if (flow?.kind !== 'ble') return;
    const scan = flow;
    error = '';
    busy = true;
    try {
      await api.pairBle(addr);
      flow = { ...scan, pairAddr: addr, pairStarted: clock() };
      now = clock();
    } catch (err) {
      error = message(err);
    } finally {
      busy = false;
    }
  }

  async function stop(): Promise<void> {
    if (flow?.kind === 'harmony') {
      try {
        await api.stopHarmony();
      } catch (err) {
        error = message(err);
      }
    }
    flow = null;
  }

  async function forgetBd(): Promise<void> {
    error = '';
    busy = true;
    try {
      await api.forgetBd();
      await refresh('bd');
    } catch (err) {
      error = message(err);
    } finally {
      busy = false;
    }
  }

  function pickKind(value: string | number): void {
    kind = value as RemoteKind;
    flow = null;
    error = '';
  }

  const currentBd = $derived(bdAddress(bt));
</script>

<div class="add-remote">
  <p class="intro">{t('add_remote.intro')}</p>

  <RadioGroup
    label={t('add_remote.kind_label')}
    options={kinds}
    value={kind}
    disabled={running || busy}
    onchange={pickKind}
  />

  {#if error}
    <Banner tone="error" message={error} />
  {/if}

  {#if kind === 'harmony'}
    <section aria-labelledby="add-remote-harmony">
      <SectionLabel id="add-remote-harmony" label={t('add_remote.harmony')} />
      <p>{t('add_remote.harmony_steps')}</p>
      {#if harmony?.kind === 'waiting'}
        <Progress label={t('add_remote.harmony_waiting')} />
        <p role="status">{t('add_remote.harmony_waiting')}</p>
        <Button variant="outlined" onclick={stop}>{t('add_remote.stop')}</Button>
      {:else if harmony?.kind === 'paired'}
        <Banner
          message={slotLabel(harmony.slot)
            ? t('add_remote.harmony_paired', {
                name: slotLabel(harmony.slot),
                slot: harmony.slot.slot,
              })
            : t('add_remote.harmony_paired_unnamed', { slot: harmony.slot.slot })}
        />
        <ListGroup label={t('add_remote.harmony')}>
          <ListRow
            title={t('add_remote.open_settings')}
            href="#/settings/remotes/{harmony.slot.slot}"
            chevron
          />
        </ListGroup>
      {:else}
        {#if harmony?.kind === 'ended'}
          <Banner tone="warning" message={t('add_remote.harmony_ended')} />
        {/if}
        <Button loading={busy} onclick={startHarmony}>
          {harmony ? t('add_remote.try_again') : t('add_remote.start_pairing')}
        </Button>
      {/if}
    </section>
  {:else if kind === 'ble'}
    <section aria-labelledby="add-remote-ble">
      <SectionLabel id="add-remote-ble" label={t('add_remote.ble')} />
      <p>{t('add_remote.ble_steps')}</p>
      {#if blePair === 'pairing' && flow?.kind === 'ble'}
        <Progress label={t('add_remote.ble_pairing', { addr: flow.pairAddr ?? '' })} />
        <p role="status">{t('add_remote.ble_pairing', { addr: flow.pairAddr ?? '' })}</p>
      {:else if blePair === 'paired'}
        <Banner message={t('add_remote.ble_paired')} />
      {:else}
        {#if blePair === 'failed'}
          <Banner tone="warning" message={t('add_remote.ble_failed')} />
        {/if}
        {#if bleScan?.kind === 'scanning'}
          <Progress label={t('add_remote.ble_scanning')} />
          <p role="status">{t('add_remote.ble_scanning')}</p>
        {:else if bleScan?.kind === 'none'}
          <Banner tone="warning" message={t('add_remote.ble_none')} />
        {/if}
        {#if bleScan && bleScan.kind !== 'none' && bleScan.found.length > 0}
          <SectionLabel id="add-remote-ble-found" label={t('add_remote.ble_pick')} level={3} />
          <ListGroup labelledby="add-remote-ble-found">
            {#each bleScan.found as device (device.addr)}
              <ListRow
                title={device.name || t('add_remote.ble_unnamed')}
                subtitle={device.addr}
                disabled={busy}
                onclick={() => pairBle(device.addr)}
                chevron
              />
            {/each}
          </ListGroup>
        {/if}
        {#if bleScan?.kind !== 'scanning'}
          <Button loading={busy} onclick={startBle}>
            {flow ? t('add_remote.try_again') : t('add_remote.search')}
          </Button>
        {/if}
      {/if}
    </section>
  {:else}
    <section aria-labelledby="add-remote-bd">
      <SectionLabel id="add-remote-bd" label={t('add_remote.bd')} />
      {#if bt && !hasPs3Host(bt)}
        <Banner tone="warning" message={t('add_remote.bd_no_ps3')} />
      {/if}
      <p>{t('add_remote.bd_steps')}</p>
      {#if bd?.kind === 'searching'}
        <Progress label={t('add_remote.bd_searching')} />
        <p role="status">{t('add_remote.bd_searching')}</p>
      {:else}
        {#if bd?.kind === 'registered'}
          <Banner message={t('add_remote.bd_registered', { addr: bd.addr })} />
        {:else if bd?.kind === 'not_found'}
          <Banner tone="warning" message={t('add_remote.bd_not_found')} />
        {/if}
        <Button loading={busy} onclick={startBd}>
          {bd ? t('add_remote.try_again') : t('add_remote.search')}
        </Button>
      {/if}
      {#if currentBd && bd?.kind !== 'searching'}
        <ListGroup label={t('add_remote.bd')}>
          <ListRow
            title={t('add_remote.bd_current', { addr: currentBd })}
            subtitle={bt?.bd_remote?.connected
              ? t('add_remote.bd_connected')
              : t('add_remote.bd_idle')}
          />
        </ListGroup>
        <Button variant="text" disabled={busy} onclick={forgetBd}>
          {t('add_remote.forget')}
        </Button>
      {/if}
    </section>
  {/if}
</div>

<style>
  .add-remote {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    padding: var(--space-4);
    max-width: 640px;
  }

  section {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: var(--space-3);
  }

  p {
    margin: 0;
  }

  .intro {
    color: var(--text-variant);
  }
</style>
