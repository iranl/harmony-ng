<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import { readRequiredAppVersion } from './app-version';

  /**
   * A wrapped app older than its Hub accepts (docs/UI_INVENTORY.md 2.3.05): Reload, Clear cache,
   * or Continue anyway, which holds until the Hub asks for a newer version still. Read each time
   * the Hub connects, so a Hub updated meanwhile is caught.
   */
  interface Props {
    hub: Pick<HubStore, 'connection'>;
    http: Pick<HubHttpClient, 'get'>;
    appVersion?: string;
    /** Loads the page again. */
    reload?: () => void;
  }

  let {
    hub,
    http,
    appVersion = __APP_VERSION__,
    reload = () => location.reload(),
  }: Props = $props();

  let required = $state<string | null>(null);
  let accepted = $state<string | null>(null);
  let reads = 0;

  $effect(() => {
    if (hub.connection !== 'connected') return;
    const run = ++reads;
    readRequiredAppVersion(http, appVersion).then(
      (version) => {
        if (run === reads) required = version;
      },
      // A Hub that does not answer /health asks nothing: the connection banner says the rest.
      () => undefined,
    );
  });

  async function clearCache(): Promise<void> {
    if ('caches' in globalThis) {
      const names = await caches.keys().catch(() => []);
      await Promise.allSettled(names.map((name) => caches.delete(name)));
    }
    reload();
  }
</script>

<Dialog
  open={required !== null && required !== accepted}
  title={t('app_version.title')}
  message={t('app_version.message', { required: required ?? '', current: appVersion })}
  confirmLabel={t('app_version.reload')}
  cancelLabel={t('app_version.continue')}
  onconfirm={reload}
  oncancel={() => (accepted = required)}
>
  <Button variant="outlined" onclick={clearCache}>{t('app_version.clear_cache')}</Button>
</Dialog>
