<script lang="ts">
  import searchIcon from '@phosphor-icons/core/assets/regular/magnifying-glass.svg?raw';
  import devicesIcon from '@phosphor-icons/core/assets/regular/television.svg?raw';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { deviceIconPaths } from '../../lib/icons/item-icons';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { fillPattern } from '../../lib/router/match';
  import { appInventory } from '../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { Device } from '../../lib/services/types';
  import { CommandSender } from './command-sender.svelte';
  import CommandList from './CommandList.svelte';
  import SendStatus from './SendStatus.svelte';
  import {
    deviceSubtitle,
    searchDevices,
    shownDevices,
    shownState,
    transportBadge,
  } from './devices';
  import InventoryGate from './InventoryGate.svelte';

  /**
   * The Devices tab (docs/UI_DESIGN.md 7.5): every device the Hub has, but those set to "Hide in
   * Devices tab", and one search over the devices and their commands. A command found is sent
   * from here, without opening its device.
   */
  interface Props {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow'>;
    hub?: Pick<HubStore, 'connection' | 'deviceStates'>;
    sender?: Pick<CommandSender, 'send' | 'status'>;
  }

  let {
    inventory = appInventory(),
    hub = getHub(),
    sender = new CommandSender(),
  }: Props = $props();

  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();

  let query = $state('');
  const searching = $derived(query.trim() !== '');
  const shown = $derived(shownDevices(inventory.devices ?? []));
  const results = $derived(searchDevices(shown, query));
  const unreachable = $derived(hub.connection === 'unreachable');
  const devicesPaths = phosphorPaths(devicesIcon);
  const searchPaths = phosphorPaths(searchIcon);
</script>

<div class="screen">
  <ScreenTitle title={t('nav.devices')} />

  <InventoryGate {inventory}>
    {#if shown.length === 0}
      <EmptyState
        message={t(inventory.devices?.length === 0 ? 'devices.none' : 'devices.all_hidden')}
      >
        {#snippet icon()}<Icon paths={devicesPaths} />{/snippet}
      </EmptyState>
    {:else}
      <TextField type="search" label={t('devices.search')} bind:value={query} />

      {#if results.devices.length > 0}
        <!-- Without a search the screen title names the list; a search shows two sections. -->
        <section>
          {#if searching}<SectionLabel label={t('nav.devices')} id="devices-label" />{/if}
          <ListGroup
            label={searching ? undefined : t('nav.devices')}
            labelledby={searching ? 'devices-label' : undefined}
          >
            {#each results.devices as device (device.id)}
              {@render deviceRow(device)}
            {/each}
          </ListGroup>
        </section>
      {/if}

      {#if results.commands.length > 0}
        <section>
          <SectionLabel label={t('devices.commands')} id="commands-label" />
          <CommandList
            matches={results.commands}
            labelledby="commands-label"
            showDevice
            {sender}
            disabled={unreachable}
          />
        </section>
      {/if}

      {#if results.devices.length === 0 && results.commands.length === 0}
        <EmptyState message={t('devices.no_match', { query: query.trim() })}>
          {#snippet icon()}<Icon paths={searchPaths} />{/snippet}
        </EmptyState>
      {/if}
      <SendStatus {sender} />
    {/if}
  </InventoryGate>
</div>

{#snippet deviceRow(device: Device)}
  <ListRow
    title={device.name}
    subtitle={deviceSubtitle(device, shownState(hub, device.id))}
    badge={transportBadge(device)}
    href={`#${fillPattern('/devices/:id', { id: device.id })}`}
    chevron
  >
    {#snippet leading()}
      <IconTile>
        {#snippet icon()}<Icon paths={deviceIconPaths(device)} />{/snippet}
      </IconTile>
    {/snippet}
  </ListRow>
{/snippet}

<style>
  .screen {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
</style>
