<script lang="ts">
  import { untrack } from 'svelte';
  import type { ActivityStep, Device } from '../../lib/services/types';
  import SequenceList from '../../features/activities/editor/SequenceList.svelte';

  /** A sequence list with its steps kept, as the activity editor keeps them. */
  interface Props {
    steps: ActivityStep[];
    devices: Device[];
    conditions?: boolean;
    rules?: boolean;
    turnsOff?: boolean;
    onsteps: (steps: ActivityStep[]) => void;
  }

  let { steps, devices, conditions, rules, turnsOff, onsteps }: Props = $props();

  // The steps it starts with.
  let current = $state.raw(untrack(() => steps));
</script>

<SequenceList
  label="Turn on"
  bind:steps={() => current, (next) => onsteps((current = next))}
  {devices}
  {conditions}
  {rules}
  {turnsOff}
/>
