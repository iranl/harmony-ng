<script lang="ts">
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { Device } from '../../../lib/services/types';
  import { CommandRun, runnableCommands } from './command-run.svelte';
  import CommandRunPanel from './CommandRunPanel.svelte';

  /**
   * Send all (docs/UI_DESIGN.md 7.5): every command of the device in its order, with a gap, to
   * find which ones it answers. Closing the sheet stops the run.
   */
  interface Props {
    open: boolean;
    device: Device;
    disabled?: boolean;
    onclose: () => void;
    http?: Pick<HubHttpClient, 'post'>;
    /** Every device, for the Home Assistant commands a Combined device's `ha` commands point at. */
    devices?: readonly Device[];
  }

  let {
    open,
    device,
    disabled = false,
    onclose,
    http = appHubHttp,
    devices = [],
  }: Props = $props();

  // The sheet sends with the client it opened with: the device page never passes another one.
  // svelte-ignore state_referenced_locally
  const run = new CommandRun(http);

  const commands = $derived(runnableCommands(device, devices));
</script>

<Sheet
  {open}
  title={t('ir_tools.send_all_title', { device: device.name })}
  closeLabel={t('actions.close')}
  {onclose}
>
  <p class="intro">{t('ir_tools.send_all_intro')}</p>
  <CommandRunPanel {run} {device} {commands} {disabled} />
</Sheet>

<style>
  .intro {
    margin: 0 0 var(--space-4);
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
