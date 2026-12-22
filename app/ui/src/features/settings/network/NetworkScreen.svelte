<script lang="ts">
  import { onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getNetworkStatus } from '../../../lib/services/network';
  import { getSystemInfo } from '../../../lib/services/system';
  import type { NetworkStatus } from '../../../lib/services/types';
  import DiscoverySwitch from '../DiscoverySwitch.svelte';
  import KernelPackagesPanel from '../KernelPackagesPanel.svelte';
  import EthernetSection from './EthernetSection.svelte';
  import type { MoveNotice } from './network-form';
  import StatusSection from './StatusSection.svelte';
  import WayBack from './WayBack.svelte';
  import WifiSection from './WifiSection.svelte';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Settings, Network (docs/UI_DESIGN.md 7.6): the state, Ethernet and IP settings, Wi-Fi and its
   * fallback networks, the USB Wi-Fi adapter's drivers and discovery (mDNS).
   */
  interface Props {
    http?: HubHttpClient;
    hub?: Pick<HubStore, 'snapshot'>;
  }

  let { http = appHubHttp, hub = getHub() }: Props = $props();

  let status = $state.raw<NetworkStatus | null>(null);
  let routes = $state('');
  let loadError = $state('');
  let notice = $state.raw<MoveNotice | null>(null);
  // Bumped by each save: the forms start again from what the Hub stored. A refresh keeps them.
  let saves = $state(0);

  // The user closed the notice of an address the Hub gave up.
  let revertSeen = $state(false);

  const reverted = $derived(status?.eth_trial?.state === 'reverted' ? status.eth_trial : null);
  const hubInfo = $derived(hub.snapshot?.hub);

  async function load(): Promise<void> {
    loadError = '';
    try {
      const next = await getNetworkStatus(http);
      if (next.eth_trial?.state === 'reverted' && status?.eth_trial?.state !== 'reverted') {
        // The settings a form may still show are gone, and so is the address the notice gives.
        saves += 1;
        notice = null;
        revertSeen = false;
      }
      status = next;
    } catch (error) {
      loadError = errorMessage(error);
    }
    // The routes are a diagnostic: the page does without them.
    getSystemInfo(http).then(
      (info) => (routes = info.network_details ?? ''),
      () => undefined,
    );
  }

  async function saved(next?: MoveNotice): Promise<void> {
    if (next) notice = next;
    await load();
    // Unread (the Hub restarting, or at another address): the forms keep what was sent.
    if (!loadError) saves += 1;
  }

  onMount(() => void load());
</script>

{#if !status}
  {#if loadError}
    <EmptyState message={t('network.load_failed', { error: loadError })}>
      {#snippet action()}
        <Button onclick={() => void load()}>{t('actions.retry')}</Button>
      {/snippet}
    </EmptyState>
  {:else}
    <p class="note" role="status">{t('app.loading')}</p>
  {/if}
{:else}
  {#if reverted && !revertSeen}
    <Banner
      tone="warning"
      message={t(`network.reverted_${reverted.reason ?? 'no_answer'}`, { ip: reverted.ip })}
      dismiss={{ label: t('actions.close'), onclick: () => (revertSeen = true) }}
    />
  {/if}
  {#if notice}
    <Banner
      tone="warning"
      message={notice.message}
      dismiss={{ label: t('actions.close'), onclick: () => (notice = null) }}
    />
    <WayBack addresses={notice.addresses} />
  {/if}

  {#if loadError}
    <p class="error" role="alert">{t('network.load_failed', { error: loadError })}</p>
  {/if}
  <StatusSection {status} {routes} onrefresh={() => void load()} />

  {#key saves}
    <EthernetSection
      {http}
      config={status.config}
      adapterInUse={status.wifi_usb_adapter === true}
      hubId={hubInfo?.hub_id}
      mdns={hubInfo?.mdns_enabled ?? false}
      onsaved={saved}
    />
    <WifiSection
      {http}
      ssid={status.wifi_ssid ?? ''}
      fallbacks={status.wifi_fallbacks}
      country={status.wifi_country}
      hubId={hubInfo?.hub_id}
      mdns={hubInfo?.mdns_enabled ?? false}
      onsaved={saved}
    />
  {/key}

  <KernelPackagesPanel names={['usb-wifi']} {http} />
  <DiscoverySwitch {http} />
{/if}

<style>
  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }

  .error {
    margin: var(--space-2) 0 0;
    color: var(--error);
    font-size: var(--size-label);
  }
</style>
