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
   * A Hub setting that is a switch needing no other field (docs/API.md 1.9): it saves at once and
   * says so (docs/UI_DESIGN.md 10.2), then shows what the Hub stored; a refused save turns it back.
   */
  interface Props {
    setting: 'mdns_enabled' | 'legacy_enabled';
    title: string;
    label: string;
    description: string;
    /** What the snackbar says once the Hub stored it on, or off. */
    onMessage: string;
    offMessage: string;
    failedMessage: (error: string) => string;
    /** Shown with Retry when the Hub settings cannot be read. */
    loadFailedMessage: string;
    http?: Pick<HubHttpClient, 'get' | 'post'>;
  }

  let {
    setting,
    title,
    label,
    description,
    onMessage,
    offMessage,
    failedMessage,
    loadFailedMessage,
    http = appHubHttp,
  }: Props = $props();

  let enabled = $state(false);
  let ready = $state(false);
  let saving = $state(false);
  let loadFailed = $state(false);

  async function load(): Promise<void> {
    loadFailed = false;
    try {
      enabled = (await getHubSettings(http))[setting];
      ready = true;
    } catch {
      loadFailed = true;
    }
  }

  onMount(() => void load());

  async function change(value: boolean): Promise<void> {
    saving = true;
    try {
      enabled = (await saveHubSettings(http, { [setting]: value }))[setting];
      appSnackbar().show(enabled ? onMessage : offMessage);
    } catch (error) {
      enabled = !value;
      appSnackbar().show(failedMessage(errorMessage(error)));
    } finally {
      saving = false;
    }
  }
</script>

<SectionLabel label={title} />
{#if loadFailed}
  <p class="error">{loadFailedMessage}</p>
  <div class="actions">
    <Button variant="tonal" onclick={() => void load()}>{t('actions.retry')}</Button>
  </div>
{:else if ready}
  <SwitchRow
    {label}
    {description}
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
