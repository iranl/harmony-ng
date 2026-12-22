<script lang="ts">
  import fileIcon from '@phosphor-icons/core/assets/regular/file-arrow-up.svg?raw';
  import linkIcon from '@phosphor-icons/core/assets/regular/link.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { HubHttpClient } from '../../../lib/services/http';
  import {
    installArchive,
    installDevUrl,
    isPluginArchiveName,
    isPluginUrl,
    PLUGIN_ARCHIVE_MAX_BYTES,
  } from '../../../lib/services/plugins';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * The installs that do not come from the marketplace (docs/UI_INVENTORY.md 15.06): an archive
   * built locally, and a development plugin from the raw files at a URL.
   */
  interface Props {
    http: HubHttpClient;
    canInstall: boolean;
    oninstalled: () => Promise<void>;
  }

  let { http, canInstall, oninstalled }: Props = $props();

  let fileInput = $state<HTMLInputElement>();
  let urlOpen = $state(false);
  let url = $state('');
  let urlError = $state<string | undefined>();
  let busy = $state(false);
  const filePaths = phosphorPaths(fileIcon);
  const linkPaths = phosphorPaths(linkIcon);

  async function install(run: () => Promise<unknown>): Promise<boolean> {
    busy = true;
    try {
      await run();
      appSnackbar().show(t('plugins.installed_manual'));
      await oninstalled();
      return true;
    } catch (error) {
      appSnackbar().show(t('plugins.install_failed', { error: errorMessage(error) }));
      return false;
    } finally {
      busy = false;
    }
  }

  async function upload(file: File): Promise<void> {
    if (!isPluginArchiveName(file.name)) {
      appSnackbar().show(t('plugins.archive_type'));
    } else if (file.size > PLUGIN_ARCHIVE_MAX_BYTES) {
      appSnackbar().show(t('plugins.archive_too_large'));
    } else {
      await install(async () => installArchive(http, new Uint8Array(await file.arrayBuffer())));
    }
  }

  async function installUrl(): Promise<void> {
    urlError = isPluginUrl(url.trim()) ? undefined : t('plugins.url_invalid');
    if (urlError) return;
    if (await install(() => installDevUrl(http, url.trim()))) {
      urlOpen = false;
      url = '';
    }
  }
</script>

<SectionLabel label={t('plugins.manual')} id="manual-label" />
<ListGroup labelledby="manual-label">
  <ListRow
    title={t('plugins.upload')}
    subtitle={t('plugins.upload_hint')}
    disabled={!canInstall || busy}
    onclick={() => fileInput?.click()}
  >
    {#snippet leading()}
      <IconTile>{#snippet icon()}<Icon paths={filePaths} />{/snippet}</IconTile>
    {/snippet}
  </ListRow>
  <ListRow
    title={t('plugins.dev_url')}
    subtitle={t('plugins.dev_url_hint')}
    disabled={!canInstall || busy}
    onclick={() => (urlOpen = true)}
  >
    {#snippet leading()}
      <IconTile>{#snippet icon()}<Icon paths={linkPaths} />{/snippet}</IconTile>
    {/snippet}
  </ListRow>
</ListGroup>

<input
  bind:this={fileInput}
  class="file"
  type="file"
  accept=".gz,.tgz,application/gzip"
  aria-label={t('plugins.upload')}
  onchange={(event) => {
    const file = event.currentTarget.files?.[0];
    event.currentTarget.value = '';
    if (file) void upload(file);
  }}
/>

<Sheet
  open={urlOpen}
  title={t('plugins.dev_url')}
  closeLabel={t('actions.close')}
  onclose={() => (urlOpen = false)}
>
  <form
    class="url"
    novalidate
    onsubmit={(event) => {
      event.preventDefault();
      void installUrl();
    }}
  >
    <p class="note">{t('plugins.dev_url_warning')}</p>
    <TextField label={t('plugins.dev_url_field')} type="url" bind:value={url} error={urlError} />
    <Button type="submit" loading={busy}>{t('plugins.install')}</Button>
  </form>
</Sheet>

<style>
  .file {
    display: none;
  }

  .url {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
  }
</style>
