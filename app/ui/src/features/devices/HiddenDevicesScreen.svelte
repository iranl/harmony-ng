<script lang="ts">
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { appInventory } from '../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import DeviceRow from './DeviceRow.svelte';
  import { hiddenDevices } from './devices';
  import InventoryGate from './InventoryGate.svelte';

  /**
   * The devices set to "Hide in Devices" (docs/UI_DESIGN.md 7.5), which the Devices tab leaves
   * out: each opens its page, and its settings from there.
   */
  interface Props {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow'>;
    hub?: Pick<HubStore, 'connection' | 'deviceStates'>;
  }

  let { inventory = appInventory(), hub = getHub() }: Props = $props();

  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();

  const hidden = $derived(hiddenDevices(inventory.devices ?? []));
</script>

<InventoryGate {inventory}>
  {#if hidden.length > 0}
    <ListGroup label={t('screen.hidden_devices')}>
      {#each hidden as device (device.id)}
        <DeviceRow {device} {hub} />
      {/each}
    </ListGroup>
  {:else}
    <EmptyState message={t('devices.none_hidden')} />
  {/if}
</InventoryGate>
