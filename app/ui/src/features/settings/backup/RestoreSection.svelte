<script lang="ts">
  import { onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import {
    backupTarget,
    backupTargets,
    checkBackup,
    isNetworkSection,
    targetOfFile,
    type BackupProblem,
    type BackupSection,
    type BackupTarget,
  } from '../../../lib/services/backup';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { partLabel, secretOwners } from './parts';
  import type { RestoreJob } from './restore-job.svelte';
  import RestoreReport from './RestoreReport.svelte';

  /**
   * Restore (docs/UI_INVENTORY.md 14.02, 14.03): a type, a file or pasted text, checked here
   * before anything is sent; the network sections of a full backup only with the option, which
   * is off by default and says what it risks.
   */
  interface Props {
    http: HubHttpClient;
    job: RestoreJob;
    /** False on older firmware, which clears the passwords a file was downloaded without. */
    hubKeepsSecrets: boolean;
  }

  let { http, job, hubKeepsSecrets }: Props = $props();

  const problems: Record<BackupProblem['reason'], MessageKey> = {
    empty: 'backup.problem_empty',
    not_json: 'backup.problem_not_json',
    json_for_text: 'backup.problem_json_for_text',
    bundle_for_section: 'backup.problem_bundle_for_section',
    not_bundle: 'backup.problem_not_bundle',
    no_items: 'backup.problem_no_items',
    invalid: 'backup.problem_invalid',
  };

  let target = $state<BackupTarget>('bundle');
  let file = $state<{ name: string; text: string } | null>(null);
  let pasted = $state('');
  let restoreNetwork = $state(false);
  let confirming = $state(false);
  let fileInput = $state<HTMLInputElement>();

  const info = $derived(backupTarget(target));
  const text = $derived(file?.text ?? pasted);
  const check = $derived(text.trim() ? checkBackup(target, text) : null);
  // A single Wi-Fi or Ethernet file is a network restore by its type; a full backup by the option.
  const touchesNetwork = $derived(info.network === true || (target === 'bundle' && restoreNetwork));
  const leftOut = $derived(check?.ok && check.leftOut?.length ? secretOwners(check.leftOut) : '');
  const replaced = $derived(
    check?.ok
      ? check.sections.filter(
          (section) => target !== 'bundle' || restoreNetwork || !isNetworkSection(section.key),
        )
      : [],
  );

  // A restore that ended every session is compared once the user signed in again.
  onMount(() => {
    if (job.phase.phase === 'sign-in') void job.check(http);
  });

  async function pick(picked: File): Promise<void> {
    const content = await picked.text();
    file = { name: picked.name, text: content };
    target = targetOfFile(picked.name, content) ?? target;
  }

  function sectionText(section: BackupSection): string {
    return section.count === undefined
      ? partLabel(section.key)
      : t('backup.section_count', { name: partLabel(section.key), count: section.count });
  }

  function restore(): void {
    confirming = false;
    if (!check?.ok) return;
    void job.restore(http, target, check.payload, target === 'bundle' && restoreNetwork);
  }
</script>

<SectionLabel label={t('backup.restore')} />
<div class="form">
  <SelectField
    label={t('backup.type')}
    options={backupTargets.map((option) => ({ value: option.id, label: partLabel(option.id) }))}
    value={target}
    onchange={(value) => (target = value as BackupTarget)}
    disabled={job.busy}
  />

  <div class="file">
    <Button variant="tonal" disabled={job.busy} onclick={() => fileInput?.click()}>
      {t('backup.choose_file')}
    </Button>
    {#if file}
      <span class="name">{file.name}</span>
      <Button variant="text" size="small" disabled={job.busy} onclick={() => (file = null)}>
        {t('backup.clear_file')}
      </Button>
    {/if}
    <input
      bind:this={fileInput}
      class="hidden"
      type="file"
      aria-label={t('backup.choose_file')}
      onchange={(event) => {
        const picked = event.currentTarget.files?.[0];
        event.currentTarget.value = '';
        if (picked) void pick(picked);
      }}
    />
  </div>

  {#if !file}
    <label class="paste">
      <span class="label">{t('backup.paste')}</span>
      <textarea
        bind:value={pasted}
        rows="5"
        spellcheck="false"
        disabled={job.busy}
        placeholder={t('backup.paste_placeholder')}></textarea>
    </label>
  {/if}

  {#if target === 'bundle'}
    <SwitchRow
      label={t('backup.network')}
      description={t('backup.network_hint')}
      bind:checked={restoreNetwork}
      disabled={job.busy}
    />
  {/if}
  {#if touchesNetwork}
    <Banner tone="warning" message={t('backup.network_warning')} />
  {/if}
  {#if info.endsSessions}
    <p class="note">{t('backup.sessions_end')}</p>
  {/if}

  {#if check && !check.ok}
    <p class="problem" role="alert">
      {t(problems[check.problem.reason], {
        section: 'section' in check.problem ? partLabel(check.problem.section) : '',
        type: partLabel(target),
      })}
    </p>
  {:else if check?.ok}
    <p class="note" role="status">
      {t('backup.check_ok', { sections: check.sections.map(sectionText).join(', ') })}
    </p>
    {#if leftOut && hubKeepsSecrets}
      <p class="note">{t('backup.left_out', { parts: leftOut })}</p>
    {:else if leftOut}
      <Banner tone="warning" message={t('backup.left_out_old_firmware', { parts: leftOut })} />
    {/if}
  {/if}

  <div>
    <Button disabled={!check?.ok || job.busy} onclick={() => (confirming = true)}>
      {t('backup.restore_button')}
    </Button>
  </div>
</div>

<RestoreReport {http} {job} />

<Dialog
  open={confirming}
  destructive
  title={t('backup.confirm_title', { type: partLabel(target) })}
  message={t('backup.confirm_message', { sections: replaced.map(sectionText).join(', ') })}
  confirmLabel={t('backup.restore_button')}
  cancelLabel={t('actions.cancel')}
  onconfirm={restore}
  oncancel={() => (confirming = false)}
>
  {#if touchesNetwork}<p class="problem">{t('backup.network_warning')}</p>{/if}
</Dialog>

<style>
  .form {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .file {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }

  .name {
    font-family: var(--font-mono);
    font-size: var(--size-caption);
    overflow-wrap: anywhere;
  }

  .hidden {
    display: none;
  }

  .paste {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
  }

  .label {
    color: var(--text-variant);
    font-size: var(--size-label);
  }

  textarea {
    box-sizing: border-box;
    width: 100%;
    padding: var(--space-3);
    border: 1px solid var(--outline);
    border-radius: var(--radius-chip);
    background: var(--card);
    color: var(--text);
    font-family: var(--font-mono);
    font-size: var(--size-caption);
    resize: vertical;
  }

  textarea:focus-visible {
    outline: 2px solid var(--focus-ring);
    outline-offset: 1px;
  }

  .note,
  .problem {
    margin: 0;
    font-size: var(--size-caption);
  }

  .note {
    color: var(--text-variant);
  }

  .problem {
    color: var(--error);
  }
</style>
