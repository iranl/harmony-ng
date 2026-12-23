<script lang="ts">
  import Chip from '../../lib/components/Chip.svelte';
  import StatusDot from '../../lib/components/StatusDot.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import type { Device } from '../../lib/services/types';
  import { powerState, shownState, stateDetails } from './devices';

  /**
   * A device's state (docs/UI_DESIGN.md 9): its power with a dot, then a chip for each thing its
   * source reports. A device with no state source shows nothing.
   */
  interface Props {
    device: Device;
    hub: Pick<HubStore, 'connection' | 'deviceStates'>;
    /** Says whose state it is, where several devices show theirs. */
    named?: boolean;
  }

  let { device, hub, named = false }: Props = $props();

  const state = $derived(shownState(hub, device.id));
  const power = $derived(powerState(state, device));
</script>

{#if power}
  <!-- role: Safari drops the list, and its name, from a list without markers. -->
  <ul
    class="state-strip"
    role="list"
    aria-label={named ? `${t('devices.state')} · ${device.name}` : t('devices.state')}
  >
    <li class="power">
      <StatusDot
        label={named ? `${device.name} · ${power.label}` : power.label}
        tone={power.tone}
      />
    </li>
    {#each stateDetails(state, true, device) as detail, index (index)}
      <li><Chip label={detail} /></li>
    {/each}
  </ul>
{/if}

<style>
  .state-strip {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
    min-width: 0;
    margin: 0;
    padding: 0;
    list-style: none;
  }

  .state-strip > li {
    min-width: 0;
    max-width: 100%;
    overflow-wrap: anywhere;
  }

  .power {
    margin-inline-end: var(--space-2);
  }
</style>
