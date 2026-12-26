<script lang="ts">
  import ScrollStrip from '../../lib/components/ScrollStrip.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import type { Device } from '../../lib/services/types';
  import { shownState } from '../devices/devices';
  import StateStrip from '../devices/StateStrip.svelte';

  /**
   * The state strip of the running remote (docs/UI_DESIGN.md 7.3): the state of each device that
   * has one. On a compact window it is one row that scrolls sideways, and the D-pad gives back its
   * height, so the keypad stays in view.
   */
  interface Props {
    devices: readonly Device[];
    hub: Pick<HubStore, 'connection' | 'deviceStates'>;
  }

  let { devices, hub }: Props = $props();

  const stated = $derived(devices.filter(({ id }) => shownState(hub, id)));
</script>

{#if stated.length}
  <div class="states">
    <ScrollStrip label={t('devices.state')} wraps>
      <div class="row">
        {#each stated as device (device.id)}
          <StateStrip {device} {hub} named />
        {/each}
      </div>
    </ScrollStrip>
  </div>
{/if}

<style>
  .row {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2) var(--space-5);
  }

  /* The compact window of docs/UI_DESIGN.md 6.1. */
  @media (max-width: 599.98px), (max-height: 479.98px) {
    .row {
      flex-wrap: nowrap;
    }

    .row > :global(.state-strip) {
      flex-wrap: nowrap;
    }

    /*
     * The row and the gap under it, for the D-pad of the keypad that follows. The row is as high as
     * its chips: 32px is the min-height in Chip.svelte.
     */
    .states ~ :global(*) {
      --dpad-less: calc(32px + var(--space-4));
    }
  }
</style>
