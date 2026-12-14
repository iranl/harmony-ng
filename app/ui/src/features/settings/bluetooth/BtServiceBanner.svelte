<script lang="ts">
  import { onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import type { SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getServices, setServiceEnabled } from '../../../lib/services/system';
  import type { HubServices } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Says when Bluetooth does not run on the Hub (docs/API.md 1.6): turned off, with the switch to
   * turn it on again, or stopped while on.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    snackbar: Pick<SnackbarService, 'show'>;
    /** `hub_btstack` runs, as the last status said; unknown before it. */
    running: boolean | undefined;
  }

  let { http, snackbar, running }: Props = $props();

  let services = $state<HubServices | null>(null);

  async function read(): Promise<void> {
    try {
      services = await getServices(http);
    } catch {
      // An older Hub: the status still says whether hub_btstack runs.
    }
  }

  async function turnOn(): Promise<void> {
    try {
      await setServiceEnabled(http, 'bt', true);
      snackbar.show(t('bt.turned_on'));
    } catch (error) {
      snackbar.show(t('bt.failed', { error: errorMessage(error) }), { duration: 8000 });
    }
    await read();
  }

  // A stack that runs again was turned on, here or elsewhere.
  $effect(() => {
    if (running && services?.bt_enabled === false) void read();
  });

  onMount(() => void read());
</script>

{#if services?.bt_enabled === false}
  <Banner
    tone="warning"
    message={t('bt.service_disabled')}
    action={{ label: t('bt.turn_on'), onclick: () => void turnOn() }}
  />
{:else if running === false}
  <Banner tone="warning" message={t('bt.service_off')} />
{/if}
