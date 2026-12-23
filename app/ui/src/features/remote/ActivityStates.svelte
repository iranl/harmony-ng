<script lang="ts">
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
  let room = $state(0);
  let needed = $state(0);
  // A stop for the keyboard only while there is something to scroll to.
  const scrolls = $derived(needed > room);
  let scrolled = $state(0);
  const more = $derived(scrolled < needed - room - 1);
</script>

{#if stated.length}
  <!-- svelte-ignore a11y_no_noninteractive_tabindex -->
  <div
    class="states"
    class:more
    role="group"
    aria-label={t('devices.state')}
    tabindex={scrolls ? 0 : undefined}
    bind:clientWidth={room}
    onscroll={({ currentTarget }) => (scrolled = currentTarget.scrollLeft)}
    {@attach () => {
      // The strip starts at its beginning each time it comes back.
      scrolled = 0;
    }}
  >
    <div class="row" bind:offsetWidth={needed}>
      {#each stated as device (device.id)}
        <StateStrip {device} {hub} named />
      {/each}
    </div>
  </div>
{/if}

<style>
  .states {
    border-radius: var(--radius-chip);
  }

  .states:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .row {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2) var(--space-5);
  }

  /* The compact window of docs/UI_DESIGN.md 6.1. */
  @media (max-width: 599.98px), (max-height: 479.98px) {
    .states {
      overflow-x: auto;
      scrollbar-width: none;
    }

    /* In place of a scrollbar: the row goes on that way. The mask would cut the focus ring off. */
    .states.more:not(:focus-visible) {
      mask-image: linear-gradient(to right, #000 calc(100% - var(--space-7)), transparent);
    }

    .row {
      width: max-content;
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
