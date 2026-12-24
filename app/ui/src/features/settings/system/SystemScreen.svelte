<script lang="ts">
  import { onMount } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { formatNumber, t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp, appInventory } from '../../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import {
    canRevertToStock,
    getDiskSpace,
    getSystemInfo,
    kernelRelease,
    loadAverages,
  } from '../../../lib/services/system';
  import type { DiskSpace, SystemInfo } from '../../../lib/services/types';
  import KernelPackagesPanel from '../KernelPackagesPanel.svelte';
  import { formatMegabytes, formatUptime, uptimeSeconds } from './format';
  import IrOutputsSection from './IrOutputsSection.svelte';
  import LogsSection from './LogsSection.svelte';
  import { getActivityNames } from './overview';
  import RevertSection from './RevertSection.svelte';
  import ServicesSection from './ServicesSection.svelte';
  import UsbBootSection from './UsbBootSection.svelte';
  import UsbStorageSection from './UsbStorageSection.svelte';

  /**
   * Settings, System (docs/UI_DESIGN.md 7.6): status, storage (a USB stick too) and drivers, the
   * system's state, the RF and Bluetooth services, the logs, and the revert to the stock firmware.
   */
  interface Props {
    http?: HubHttpClient;
    hub?: Pick<HubStore, 'activityState' | 'connection'> & Partial<Pick<HubStore, 'snapshot'>>;
    inventory?: Pick<InventoryStore, 'devices' | 'follow'>;
  }

  let { http = appHubHttp, hub = getHub(), inventory = appInventory() }: Props = $props();

  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();

  let info = $state.raw<SystemInfo | null>(null);
  let disk = $state.raw<DiskSpace | null>(null);
  let activityNames = $state.raw<ReadonlyMap<string, string> | null>(null);
  let infoFailed = $state(false);
  let diskFailed = $state(false);

  async function loadInfo(): Promise<void> {
    try {
      info = await getSystemInfo(http);
      infoFailed = false;
    } catch {
      infoFailed = true;
    }
  }

  async function loadDisk(): Promise<void> {
    try {
      disk = await getDiskSpace(http);
      diskFailed = false;
    } catch {
      diskFailed = true;
    }
  }

  onMount(() => {
    void loadInfo();
    void loadDisk();
    getActivityNames(http).then(
      (names) => (activityNames = names),
      () => undefined,
    );
  });

  const devices = $derived(inventory.devices);
  const isLinux = $derived(info?.platform === 'linux');
  const caps = $derived(info?.capabilities);
  const irOutputs = $derived(hub.snapshot?.hub.ir_outputs ?? 3);
  const commands = $derived(
    devices ? devices.reduce((sum, device) => sum + device.commands.length, 0) : null,
  );

  const activity = $derived.by(() => {
    const id = hub.activityState?.activity;
    if (id === undefined) return undefined;
    if (id === '-1') return t('system.activity_none');
    return t('system.activity_value', { name: activityNames?.get(id) ?? id, id });
  });

  const uptime = $derived.by(() => {
    const seconds = info ? uptimeSeconds(info.uptime) : null;
    return seconds === null ? info?.uptime : formatUptime(seconds);
  });

  // `/cache` on the data file system (one partition, a USB stick): its space is the data's.
  const cacheShown = $derived(disk !== null && !disk.cache_shared && disk.cache_total_kb > 0);

  const zram = $derived.by(() => {
    if (!info) return undefined;
    if (!info.zram_available) return t('system.zram_off');
    if (info.swap_total_kb <= 0) return t('system.zram_on');
    return t('system.zram_use', {
      used: formatMegabytes(info.swap_used_kb),
      total: formatMegabytes(info.swap_total_kb),
      percent: formatNumber(info.swap_used_kb / info.swap_total_kb, { style: 'percent' }),
    });
  });
</script>

<SectionLabel label={t('system.status')} id="status-label" />
<ListGroup labelledby="status-label">
  <ListRow title={t('system.uptime')} value={uptime ?? '–'} />
  <ListRow title={t('system.activity')} value={activity ?? '–'} />
  <ListRow title={t('system.devices')} value={devices ? formatNumber(devices.length) : '–'} />
  <ListRow title={t('system.commands')} value={commands === null ? '–' : formatNumber(commands)} />
  {#if irOutputs >= 7 && caps?.ir_tx !== false}
    <ListRow title={t('system.ir_outputs')} value={formatNumber(irOutputs)} />
  {/if}
</ListGroup>

{#if irOutputs >= 7 && caps?.ir_tx !== false}
  <IrOutputsSection
    {http}
    outputs={irOutputs}
    {devices}
    disabled={hub.connection !== 'connected'}
  />
{/if}

<SectionLabel label={t('system.storage')} id="storage-label" />
{#if diskFailed}<p class="error">{t('system.load_failed')}</p>{/if}
<ListGroup labelledby="storage-label">
  {#if disk}
    <ListRow
      title={t('system.data')}
      subtitle={t('system.used_of', {
        used: formatMegabytes(disk.used_kb),
        total: formatMegabytes(disk.total_kb),
      })}
      value={t('system.free', { size: formatMegabytes(disk.free_kb) })}
    />
    {#if cacheShown}
      <ListRow
        title={t('system.cache')}
        subtitle={t('system.used_of', {
          used: formatMegabytes(disk.cache_used_kb),
          total: formatMegabytes(disk.cache_total_kb),
        })}
        value={t('system.free', { size: formatMegabytes(disk.cache_free_kb) })}
      />
    {/if}
  {/if}
</ListGroup>
<div class="actions">
  <Button context="storage-label" variant="text" onclick={() => void loadDisk()}>
    {t('system.refresh')}
  </Button>
</div>

{#if !isLinux}
  <UsbBootSection {http} />
  <UsbStorageSection {http} />

  <KernelPackagesPanel names={['usb-storage', 'usb-wifi']} {http} />
{/if}

<SectionLabel label={t('system.system')} id="system-label" />
{#if infoFailed}<p class="error">{t('system.load_failed')}</p>{/if}
{#if info}
  <ListGroup labelledby="system-label">
    <ListRow title={t('system.kernel')} value={kernelRelease(info.kernel)} />
    <ListRow title={t('system.firmware')} value={info.firmware} />
    <ListRow title={t('system.load')} value={loadAverages(info.loadavg)} />
    <ListRow
      title={t('system.memory')}
      subtitle={t('system.memory_detail', {
        free: formatMegabytes(info.mem_free_kb),
        total: formatMegabytes(info.mem_total_kb),
      })}
      value={t('system.available', { size: formatMegabytes(info.mem_available_kb) })}
    />
    {#if !isLinux || info.zram_available}
      <ListRow title={t('system.zram')} value={zram} />
    {/if}
  </ListGroup>
{/if}
<div class="actions">
  <Button context="system-label" variant="text" onclick={() => void loadInfo()}>
    {t('system.refresh')}
  </Button>
</div>

<ServicesSection {http} showRf={caps?.rf !== false} showBt={caps?.bt !== false} />

<LogsSection {http} level={info?.log_level ?? null} connected={hub.connection === 'connected'} />

{#if !isLinux}
  <RevertSection {http} available={info ? canRevertToStock(info.kernel) : null} />
{/if}

<style>
  .actions {
    display: flex;
    justify-content: flex-end;
    margin-top: var(--space-1);
  }

  .error {
    margin: 0 0 var(--space-2);
    color: var(--error);
    font-size: var(--size-label);
  }
</style>
