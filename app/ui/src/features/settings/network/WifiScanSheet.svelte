<script lang="ts">
  import high from '@phosphor-icons/core/assets/regular/wifi-high.svg?raw';
  import low from '@phosphor-icons/core/assets/regular/wifi-low.svg?raw';
  import medium from '@phosphor-icons/core/assets/regular/wifi-medium.svg?raw';
  import none from '@phosphor-icons/core/assets/regular/wifi-none.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { scanWifi } from '../../../lib/services/network';
  import type { WifiNetwork } from '../../../lib/services/types';
  import { isOpenNetwork, signalLevel, type SignalLevel } from './network-form';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * The networks the Hub hears (docs/UI_INVENTORY.md 13.06), strongest first as the Hub sorts
   * them; picking one fills the Wi-Fi form and closes the sheet.
   */
  interface Props {
    open: boolean;
    http: Pick<HubHttpClient, 'get'>;
    onpick: (network: WifiNetwork) => void;
    onclose: () => void;
  }

  let { open, http, onpick, onclose }: Props = $props();

  let networks = $state.raw<WifiNetwork[] | null>(null);
  let error = $state('');
  let scanning = $state(false);
  // A scan takes up to 30 s: the answer of one started before the last opening is dropped.
  let scans = 0;

  const icons: Record<SignalLevel, readonly string[]> = {
    strong: phosphorPaths(high),
    good: phosphorPaths(medium),
    fair: phosphorPaths(low),
    weak: phosphorPaths(none),
  };

  async function scan(): Promise<void> {
    const run = ++scans;
    scanning = true;
    error = '';
    try {
      const found = (await scanWifi(http)).networks;
      if (run === scans) networks = found;
    } catch (failure) {
      if (run === scans) error = errorMessage(failure);
    } finally {
      if (run === scans) scanning = false;
    }
  }

  // Each opening scans again: the networks around change.
  $effect(() => {
    if (open) void scan();
  });
</script>

<Sheet {open} title={t('network.scan_title')} closeLabel={t('actions.close')} {onclose}>
  {#if scanning}
    <p class="note" role="status">{t('network.scanning')}</p>
  {:else if error}
    <p class="error" role="alert">{t('network.scan_failed', { error })}</p>
  {:else if networks?.length === 0}
    <p class="note">{t('network.scan_empty')}</p>
  {:else if networks}
    <ListGroup label={t('network.scan_title')}>
      {#each networks as network, index (network.bssid || `#${index}`)}
        {@const level = signalLevel(network.signal)}
        <ListRow
          title={network.ssid}
          subtitle={t(`network.signal_${level}`, { dbm: network.signal })}
          badge={isOpenNetwork(network.security) ? t('network.open_badge') : network.security}
          onclick={() => onpick(network)}
        >
          {#snippet leading()}
            <IconTile>
              {#snippet icon()}<Icon paths={icons[level]} />{/snippet}
            </IconTile>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {/if}
  <div class="actions">
    <Button variant="text" disabled={scanning} onclick={() => void scan()}>
      {t('network.scan_again')}
    </Button>
  </div>
</Sheet>

<style>
  .note,
  .error {
    margin: 0;
    font-size: var(--size-body);
  }

  .note {
    color: var(--text-variant);
  }

  .error {
    color: var(--error);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    margin-top: var(--space-3);
  }
</style>
