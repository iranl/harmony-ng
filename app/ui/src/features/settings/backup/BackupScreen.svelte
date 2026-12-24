<script lang="ts">
  import downloadIcon from '@phosphor-icons/core/assets/regular/download-simple.svg?raw';
  import Banner from '../../../lib/components/Banner.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import {
    backupFileText,
    backupTargets,
    exportBackup,
    secretsLeftOut,
    type BackupTargetInfo,
  } from '../../../lib/services/backup';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import { partLabel } from './parts';
  import { appRestoreJob, type RestoreJob } from './restore-job.svelte';
  import GistBackupSection from './GistBackupSection.svelte';
  import RestoreSection from './RestoreSection.svelte';
  import { saveFile } from './save-file';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Settings, Backup (docs/UI_DESIGN.md 7.6; docs/UI_INVENTORY.md 14): download each backup the
   * Hub keeps, without its passwords and keys unless asked for, and restore one after checking it.
   */
  interface Props {
    http?: HubHttpClient;
    job?: RestoreJob;
    hub?: HubStore;
  }

  let { http = appHubHttp, job = appRestoreJob(), hub = getHub() }: Props = $props();

  // Older firmware puts the passwords in every download (docs/API.md 9.1): there is no choice.
  const canLeaveOut = $derived(hub.snapshot?.hub.capabilities.includes('backup_secrets') ?? true);
  let includeSecrets = $state(false);
  const withSecrets = $derived(includeSecrets || !canLeaveOut);

  // What a download holds that its name does not say: its secrets, and that the full backup
  // carries the Hub id, which has no download of its own.
  function hint(target: BackupTargetInfo): string {
    const holdsSecrets =
      target.secrets === 'always' || (target.secrets === 'optional' && withSecrets);
    if (target.id === 'bundle')
      return t(holdsSecrets ? 'backup.bundle_hint' : 'backup.bundle_hint_no_secrets');
    return holdsSecrets ? t('backup.secret_hint') : target.file;
  }

  /** A full backup that holds the passwords says so in its name, so it is not shared by mistake. */
  function fileName(target: BackupTargetInfo, value: unknown): string {
    return target.id === 'bundle' && !secretsLeftOut(value)
      ? 'harmony_backup_bundle_with_passwords.json'
      : target.file;
  }

  let downloading = $state<string | null>(null);
  /** A gist backup opened for the restore form */
  let opened = $state<{ name: string; text: string } | null>(null);
  const downloadPaths = phosphorPaths(downloadIcon);

  async function download(target: BackupTargetInfo): Promise<void> {
    downloading = target.id;
    try {
      const asked = target.secrets === 'optional' && includeSecrets;
      const value = await exportBackup(http, target.id, asked);
      saveFile(fileName(target, value), backupFileText(value));
    } catch (error) {
      appSnackbar().show(t('backup.download_failed', { error: errorMessage(error) }));
    } finally {
      downloading = null;
    }
  }
</script>

<SectionLabel label={t('backup.download')} id="download-label" />
<p class="note">{t('backup.download_note')}</p>
<div class="secrets">
  {#if canLeaveOut}
    <SwitchRow
      label={t('backup.secrets')}
      description={t('backup.secrets_hint')}
      bind:checked={includeSecrets}
      disabled={downloading !== null}
    />
  {/if}
  {#if withSecrets}
    <Banner
      tone="warning"
      message={t(canLeaveOut ? 'backup.secrets_warning' : 'backup.secrets_old_firmware')}
    />
  {/if}
  <p class="note">{t('backup.secrets_typed')}</p>
</div>
<ListGroup labelledby="download-label">
  {#each backupTargets as target (target.id)}
    <ListRow
      title={partLabel(target.id)}
      subtitle={hint(target)}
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

<GistBackupSection {http} onopened={(file) => (opened = file)} />

<RestoreSection {http} {job} hubKeepsSecrets={canLeaveOut} {opened} />

<style>
  .secrets {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .note {
    margin: 0 0 var(--space-3);
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
