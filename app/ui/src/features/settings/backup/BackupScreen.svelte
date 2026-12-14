<script lang="ts">
  import downloadIcon from '@phosphor-icons/core/assets/regular/download-simple.svg?raw';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import {
    backupFileText,
    backupTargets,
    exportBackup,
    type BackupTargetInfo,
  } from '../../../lib/services/backup';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { partLabel } from './parts';
  import { appRestoreJob, type RestoreJob } from './restore-job.svelte';
  import RestoreSection from './RestoreSection.svelte';
  import { saveFile } from './save-file';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Settings, Backup (docs/UI_DESIGN.md 7.6; docs/UI_INVENTORY.md 14): download each backup the
   * Hub keeps, and restore one after checking it.
   */
  interface Props {
    http?: HubHttpClient;
    job?: RestoreJob;
  }

  let { http = appHubHttp, job = appRestoreJob() }: Props = $props();

  // What a download holds that its name does not say: the secrets of the file, and that the full
  // backup carries the Hub id, which has no download of its own.
  const hints: Partial<Record<BackupTargetInfo['id'], MessageKey>> = {
    bundle: 'backup.bundle_hint',
    wifi: 'backup.secret_hint',
    auth: 'backup.secret_hint',
  };

  let downloading = $state<string | null>(null);
  const downloadPaths = phosphorPaths(downloadIcon);

  async function download(target: BackupTargetInfo): Promise<void> {
    downloading = target.id;
    try {
      saveFile(target.file, backupFileText(await exportBackup(http, target.id)));
    } catch (error) {
      appSnackbar().show(t('backup.download_failed', { error: errorMessage(error) }));
    } finally {
      downloading = null;
    }
  }
</script>

<SectionLabel label={t('backup.download')} id="download-label" />
<p class="note">{t('backup.download_note')}</p>
<ListGroup labelledby="download-label">
  {#each backupTargets as target (target.id)}
    {@const hint = hints[target.id]}
    <ListRow
      title={partLabel(target.id)}
      subtitle={hint ? t(hint) : target.file}
      disabled={downloading !== null}
      onclick={() => void download(target)}
    >
      {#snippet leading()}
        <IconTile active={downloading === target.id}>
          {#snippet icon()}<Icon paths={downloadPaths} />{/snippet}
        </IconTile>
      {/snippet}
    </ListRow>
  {/each}
</ListGroup>

<RestoreSection {http} {job} />

<style>
  .note {
    margin: 0 0 var(--space-3);
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
