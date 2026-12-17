<script lang="ts">
  import Dialog from '../../lib/components/Dialog.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import { compareVersions } from '../../lib/services/plugins';
  import { readRequiredAppVersion } from './app-version';

  /**
   * A wrapped app older than its Hub accepts (docs/UI_INVENTORY.md 2.3.05). The app loads from its
   * own bundle, so a reload cannot bring a newer one: the dialog says to install the newer release,
   * with Continue anyway. That choice holds, until the app is closed, for that version and any
   * older one the Hub asks. Read each time the Hub connects, so a Hub updated meanwhile is caught.
   */
  interface Props {
    hub: Pick<HubStore, 'connection'>;
    http: Pick<HubHttpClient, 'get'>;
    appVersion?: string;
  }

  let { hub, http, appVersion = __APP_VERSION__ }: Props = $props();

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

  const open = $derived(
    required !== null && (accepted === null || compareVersions(required, accepted) > 0),
  );

  function accept(): void {
    accepted = required;
  }
</script>

<Dialog
  {open}
  variant="alert"
  title={t('app_version.title')}
  message={t('app_version.message', { required: required ?? '', current: appVersion })}
  confirmLabel={t('app_version.continue')}
  onconfirm={accept}
  oncancel={accept}
/>
