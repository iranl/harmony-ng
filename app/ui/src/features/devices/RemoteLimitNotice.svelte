<script lang="ts">
  import Banner from '../../lib/components/Banner.svelte';
  import { formatNumber, t } from '../../lib/i18n/index.svelte';
  import type { Device } from '../../lib/services/types';
  import { overRemoteLimit, REMOTE_COMMANDS_MAX } from './devices';

  /** Says that a remote's page of the device does not list all its commands, when it is so. */
  let { device }: { device: Device } = $props();
</script>

{#if overRemoteLimit(device)}
  <Banner
    tone="warning"
    message={t('devices.over_remote_limit', {
      device: device.name,
      count: formatNumber(device.commands.length),
      max: REMOTE_COMMANDS_MAX,
    })}
  />
{/if}
