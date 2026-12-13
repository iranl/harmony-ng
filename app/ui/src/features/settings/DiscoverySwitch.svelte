<script lang="ts">
  import { onMount } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../lib/components/snackbar.svelte.js';
  import SwitchRow from '../../lib/components/SwitchRow.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import { getHubSettings, saveHubSettings } from '../../lib/services/hubSettings';
  import { errorMessage } from '../../lib/util/errors';

  /**
   * mDNS discovery (docs/UI_INVENTORY.md 16.04, docs/API.md 1.11): a switch that needs no other
   * field, so it saves at once and says so (docs/UI_DESIGN.md 10.2), then shows what the Hub stored.
   */
  let { http = appHubHttp }: { http?: Pick<HubHttpClient, 'get' | 'post'> } = $props();

  let enabled = $state(false);
  let ready = $state(false);
  let saving = $state(false);
  let loadFailed = $state(false);

  async function load(): Promise<void> {
    loadFailed = false;
    try {
      enabled = (await getHubSettings(http)).mdns_enabled;
      ready = true;
    } catch {
      loadFailed = true;
    }
  }

  onMount(() => void load());

  async function change(value: boolean): Promise<void> {
    saving = true;
    try {
      enabled = (await saveHubSettings(http, { mdns_enabled: value })).mdns_enabled;
      appSnackbar().show(t(enabled ? 'discovery.on' : 'discovery.off'));
    } catch (error) {
      enabled = !value;
      appSnackbar().show(t('discovery.failed', { error: errorMessage(error) }));
    } finally {
      saving = false;
    }
  }
</script>

<SectionLabel label={t('discovery.title')} />
{#if loadFailed}
  <p class="error">{t('discovery.load_failed')}</p>
  <div class="actions">
    <Button variant="tonal" onclick={() => void load()}>{t('actions.retry')}</Button>
  </div>
{:else if ready}
  <SwitchRow
    label={t('discovery.label')}
    description={t('discovery.hint')}
    bind:checked={enabled}
    disabled={saving}
    onchange={(value) => void change(value)}
  />
{/if}

<style>
  .error {
    margin: 0;
    color: var(--error);
    font-size: var(--size-label);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    margin-top: var(--space-2);
  }
</style>
