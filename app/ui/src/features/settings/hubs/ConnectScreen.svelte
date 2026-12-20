<script lang="ts">
  import hubIcon from '@phosphor-icons/core/assets/regular/hard-drive.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import ScreenTitle from '../../../lib/components/ScreenTitle.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { appHubs, selectAppHub } from '../../../lib/services/app-hub';
  import { HubScan, type FoundHub } from '../../../lib/services/hub-scan.svelte';
  import type { HubsStore } from '../../../lib/services/hubs.svelte';
  import { nativeShell } from '../../../lib/services/platform';
  import type { HubFormDeps } from './saved-hub-form';
  import HubSheet from './HubSheet.svelte';
  import ScanSection from './ScanSection.svelte';

  /**
   * The connect screen of the wrapped apps (docs/UI_DESIGN.md 7.7, docs/UI_INVENTORY.md 17.05):
   * with no Hub chosen, the Hubs saved before, the Hubs found on the network (the scan starts by
   * itself when none is saved) and "Enter an address". The Hub chosen is remembered.
   */
  interface Props {
    hubs?: HubFormDeps['hubs'] & Pick<HubsStore, 'activeId'>;
    select?: (id: string) => Promise<boolean>;
    scan?: HubScan;
  }

  let { hubs = appHubs(), select = selectAppHub, scan = new HubScan() }: Props = $props();

  const hubPaths = phosphorPaths(hubIcon);
  const scans = nativeShell() === null;
  let sheetOpen = $state(false);
  let found = $state<{ name: string; address: string } | undefined>(undefined);

  function openSheet(from?: FoundHub): void {
    found = from && { name: from.name ?? '', address: from.url };
    sheetOpen = true;
  }
</script>

<ScreenTitle title={t('connect.title')} subtitle={scans ? t('connect.subtitle') : undefined} />

{#if hubs.hubs.length}
  <SectionLabel label={t('connect.saved')} id="connect-saved-label" />
  <ListGroup labelledby="connect-saved-label">
    {#each hubs.hubs as saved (saved.id)}
      <ListRow
        title={saved.name}
        subtitle={new URL(saved.url).host}
        chevron
        onclick={() => void select(saved.id)}
      >
        {#snippet leading()}
          <IconTile>
            {#snippet icon()}<Icon paths={hubPaths} />{/snippet}
          </IconTile>
        {/snippet}
      </ListRow>
    {/each}
  </ListGroup>
{/if}

{#if scans}
  <ScanSection saved={hubs.hubs} {scan} auto={hubs.hubs.length === 0} onadd={openSheet} />
{/if}

<div class="manual">
  <Button variant="outlined" onclick={() => openSheet()}>{t('connect.enter_address')}</Button>
</div>

<HubSheet
  open={sheetOpen}
  initial={found}
  deps={{ hubs }}
  onsaved={({ hub }) => {
    sheetOpen = false;
    void select(hub.id);
  }}
  onclose={() => (sheetOpen = false)}
/>

<style>
  .manual {
    margin-top: var(--space-5);
  }
</style>
