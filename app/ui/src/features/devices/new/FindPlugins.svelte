<script lang="ts">
  import Button, { type ButtonSize } from '../../../lib/components/Button.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { errorMessage } from '../../../lib/util/errors';
  import type { PluginTypes } from './plugin-types.svelte';

  /**
   * Reads the repositories' catalog on demand, for the device types of plugins not installed; its
   * failure stays under the button, which then retries.
   */
  interface Props {
    plugins: PluginTypes;
    size?: ButtonSize;
  }

  let { plugins, size }: Props = $props();
</script>

{#if plugins.catalog === null}
  <div>
    <Button
      variant="tonal"
      {size}
      loading={plugins.catalogLoading}
      onclick={() => void plugins.loadCatalog()}
    >
      {t('device_new.find_plugins')}
    </Button>
  </div>
{/if}
{#if plugins.catalogError}
  <p class="note" role="alert">
    {t('plugins.market_failed', { error: errorMessage(plugins.catalogError) })}
  </p>
{/if}

<style>
  .note {
    margin: 0;
    color: var(--text-variant);
  }
</style>
