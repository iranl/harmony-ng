<script lang="ts">
  import Banner from '../../lib/components/Banner.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import { connectionView } from './connection';

  /** The Hub's connection when it is not there: connecting for long, or out of reach with Retry. */
  interface Props {
    hub: Pick<HubStore, 'connection' | 'connectingVisible' | 'retry'>;
  }

  let { hub }: Props = $props();

  /** Retry was pressed: the banner stays, busy, until the Hub answers or is given up again. */
  let retrying = $state(false);

  $effect(() => {
    if (hub.connection !== 'connecting') retrying = false;
  });

  const view = $derived(connectionView(hub.connection, hub.connectingVisible, retrying));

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
