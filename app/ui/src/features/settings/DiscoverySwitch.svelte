<script lang="ts">
  import { onMount } from 'svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../lib/components/snackbar.svelte.js';
  import SwitchRow from '../../lib/components/SwitchRow.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import { getHubSettings, saveHubSettings } from '../../lib/services/hubSettings';

  /**
   * mDNS discovery (docs/UI_INVENTORY.md 16.04, docs/API.md 1.11): a switch that needs no other
   * field, so it saves at once and says so (docs/UI_DESIGN.md 10.2), then shows what the Hub stored.
   */
  let { http = appHubHttp }: { http?: Pick<HubHttpClient, 'get' | 'post'> } = $props();

  let enabled = $state(false);
  let ready = $state(false);
  let saving = $state(false);

  onMount(() => {
    getHubSettings(http).then(
      (settings) => {
        enabled = settings.mdns_enabled;
        ready = true;
      },
      () => undefined,
    );
  });

  async function change(value: boolean): Promise<void> {
    saving = true;
    try {
      enabled = (await saveHubSettings(http, { mdns_enabled: value })).mdns_enabled;
      appSnackbar().show(t(enabled ? 'discovery.on' : 'discovery.off'));
    } catch (error) {
      enabled = !value;
      appSnackbar().show(
        t('discovery.failed', { error: error instanceof Error ? error.message : '' }),
      );
    } finally {
      saving = false;
    }
  }
</script>

{#if ready}
  <SectionLabel label={t('discovery.title')} />
  <SwitchRow
    label={t('discovery.label')}
    description={t('discovery.hint')}
    bind:checked={enabled}
    disabled={saving}
    onchange={(value) => void change(value)}
  />
{/if}
