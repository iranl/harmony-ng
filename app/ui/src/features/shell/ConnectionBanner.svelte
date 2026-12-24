<script lang="ts">
  import { untrack } from 'svelte';
  import Announcer from '../../lib/components/Announcer.svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import { connectionView } from './connection';

  /** The Hub's connection when it is not there: connecting for long, or out of reach with Retry. */
  interface Props {
    hub: Pick<HubStore, 'connection' | 'connectingVisible' | 'retry'>;
    /** The Hub's name and connection, said when it is back after the banner. */
    status: string;
  }

  let { hub, status }: Props = $props();

  /** Retry was pressed: the banner stays, busy, until the Hub answers or is given up again. */
  let retrying = $state(false);

  $effect(() => {
    if (hub.connection !== 'connecting') retrying = false;
  });

  const view = $derived(connectionView(hub.connection, hub.connectingVisible, retrying));

  let away = false;
  let back = $state('');

  $effect(() => {
    if (view) {
      away = true;
      back = '';
    } else if (away && hub.connection === 'connected') {
      away = false;
      back = untrack(() => status);
    }
  });

  function retry(): void {
    // From out of reach, the store always starts connecting again.
    hub.retry();
    retrying = true;
  }
</script>

{#if view}
  <Banner
    tone={view.tone}
    message={t(view.messageKey)}
    action={view.retry ? { label: t('actions.retry'), onclick: retry, busy: view.busy } : undefined}
  />
{/if}
<Announcer message={back} />
