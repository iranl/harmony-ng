<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * About the app (UI_DESIGN.md 7.6 App): its release, the licences of the packages it bundles,
   * where to ask for help, the credit for the design it is based on (Melodious, #831), and the
   * Hub's legacy web UI, kept at /index.html while the app replaces
   * it (payload/source/http_server.c). The licences are `licenses.txt`, written next to the app by the
   * build; they are read and shown here, as a Hub serves a `.txt` file as a download.
   */
  interface Props {
    readLicences?: () => Promise<string>;
  }

  let { readLicences = fetchLicences }: Props = $props();

  const REPOSITORY = 'https://github.com/Harmony-NG/harmony-ng';
  /** The design the app is based on (docs/UI_DESIGN.md, credit). */
  const DESIGN_SOURCE = 'https://github.com/schlambos/harmony-hub-control';
  /** On the active Hub: the page's own when the base URL is empty. */
  const legacyUrl = `${appHubHttp.baseUrl}/index.html`;

  let open = $state(false);
  let licences = $state<string | null>(null);
  let failed = $state('');

  async function fetchLicences(): Promise<string> {
    const response = await fetch('licenses.txt');
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    return response.text();
  }

  /** Read once: the file changes only with the app. */
  async function load(): Promise<void> {
    failed = '';
    try {
      licences = await readLicences();
    } catch (error) {
      failed = errorMessage(error);
    }
  }

  function show(): void {
    open = true;
    if (licences === null) void load();
  }
</script>

<SectionLabel label={t('app_settings.about')} id="about-label" />
<ListGroup labelledby="about-label">
  <ListRow title={t('app_settings.version')} value={__APP_VERSION__} />
  <ListRow
    title={t('app_settings.licences')}
    subtitle={t('app_settings.licences_hint')}
    chevron
    onclick={show}
  />
  <ListRow
    title={t('app_settings.support')}
    subtitle={t('app_settings.support_hint')}
    href={REPOSITORY}
    external
  />
  <ListRow
    title={t('app_settings.design_credit')}
    subtitle="github.com/schlambos/harmony-hub-control"
    href={DESIGN_SOURCE}
    external
  />
  <ListRow
    title={t('app_settings.legacy_ui')}
    subtitle={t('app_settings.legacy_ui_hint')}
    href={legacyUrl}
    external
  />
</ListGroup>

<Sheet
  {open}
  title={t('app_settings.licences')}
  closeLabel={t('actions.close')}
  onclose={() => (open = false)}
>
  {#if licences !== null}
    <CodeBlock label={t('app_settings.licences')} text={licences} />
  {:else if failed}
    <p class="error" role="alert">{t('app_settings.licences_failed', { error: failed })}</p>
    <Button variant="text" onclick={() => void load()}>{t('actions.retry')}</Button>
  {:else}
    <p class="note" role="status">{t('app_settings.licences_loading')}</p>
  {/if}
</Sheet>

<style>
  .note,
  .error {
    margin: 0;
    font-size: var(--size-body);
  }

  .note {
    color: var(--text-variant);
  }

  .error {
    color: var(--error);
  }
</style>
