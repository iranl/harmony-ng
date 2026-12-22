<script lang="ts">
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import type { RestoreComparison } from '../../../lib/services/backup';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { RestoredSecrets } from '../../../lib/services/types';
  import { partLabel, secretOwners } from './parts';
  import type { RestoreJob } from './restore-job.svelte';

  /**
   * Where a restore stands, and its report: refused with nothing changed, or restored with what
   * the Hub stored compared to the file. A failure that may have written part of it says which
   * parts the Hub now has; none is left to look like a success.
   */
  let { http, job }: { http: HubHttpClient; job: RestoreJob } = $props();

  const phase = $derived(job.phase);
  const lines: [keyof RestoreComparison, MessageKey][] = [
    ['matching', 'backup.report_matching'],
    ['differing', 'backup.report_differing'],
    ['kept', 'backup.report_kept'],
    ['unchecked', 'backup.report_unchecked'],
  ];

  const secretLines: [keyof RestoredSecrets, MessageKey][] = [
    ['kept', 'backup.secrets_kept'],
    ['removed', 'backup.secrets_removed'],
  ];

  // The Hub's own words, under Details (docs/UI_DESIGN.md 10.3).
  const details = $derived(
    phase.phase === 'done'
      ? [phase.checkError, phase.warning].filter(Boolean).join('\n')
      : 'message' in phase
        ? phase.message
        : '',
  );

  const names = (keys: string[]) => keys.map(partLabel).join(', ');
  const checkAgain = $derived({
    label: t('backup.check_again'),
    onclick: () => void job.check(http),
  });
</script>

{#if phase.phase === 'restoring' || phase.phase === 'checking'}
  <div class="report">
    <Progress
      variant="stepped"
      value={phase.phase === 'restoring' ? 1 : 2}
      max={3}
      label={t(phase.phase === 'restoring' ? 'backup.step_restoring' : 'backup.step_checking')}
    />
  </div>
{:else if phase.phase === 'sign-in'}
  <div class="report"><p class="line" role="status">{t('backup.sign_in_to_check')}</p></div>
{:else if phase.phase !== 'idle'}
  <div class="report" aria-live="polite">
    {#if phase.phase === 'refused'}
      <Banner tone="error" message={t('backup.refused')} />
    {:else if phase.phase === 'failed'}
      <Banner tone="error" message={t('backup.failed')} action={checkAgain} />
    {:else if phase.comparison === null}
      <Banner tone="warning" message={t('backup.restored_unchecked')} action={checkAgain} />
    {:else if phase.comparison.differing.length > 0}
      <Banner tone="warning" message={t('backup.restored_differs')} />
    {:else}
      <Banner tone="info" message={t('backup.restored_checked')} />
    {/if}

    {#if phase.phase !== 'refused' && phase.comparison}
      {@const comparison = phase.comparison}
      <ul class="lines">
        {#each lines as [part, key] (part)}
          {#if comparison[part].length > 0}
            <li class="line">{t(key, { parts: names(comparison[part]) })}</li>
          {/if}
        {/each}
      </ul>
    {/if}
    {#if phase.phase === 'done' && phase.secrets}
      {@const secrets = phase.secrets}
      {#if secrets.missing.length > 0}
        <Banner
          tone="warning"
          message={t('backup.secrets_missing', { parts: secretOwners(secrets.missing) })}
        />
      {/if}
      {#each secretLines as [group, key] (group)}
        {#if secrets[group].length > 0}
          <p class="line">{t(key, { parts: secretOwners(secrets[group]) })}</p>
        {/if}
      {/each}
    {/if}
    {#if phase.phase === 'done' && phase.signInOn}
      <p class="line">{t('backup.sign_in_on')}</p>
    {/if}

    {#if details}
      <details>
        <summary>{t('backup.details')}</summary>
        <pre>{details}</pre>
      </details>
    {/if}
    <div>
      <Button variant="text" size="small" onclick={() => job.reset()}>{t('actions.close')}</Button>
    </div>
  </div>
{/if}

<style>
  .report {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    margin-top: var(--space-4);
  }

  .lines {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    margin: 0;
    padding: 0;
    list-style: none;
  }

  .line {
    margin: 0;
    font-size: var(--size-body);
  }

  summary {
    color: var(--text-variant);
    font-size: var(--size-caption);
    cursor: pointer;
  }

  pre {
    margin: var(--space-2) 0 0;
    font-family: var(--font-mono);
    font-size: var(--size-caption);
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }
</style>
