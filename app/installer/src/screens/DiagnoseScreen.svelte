<!-- The way to the Hub and the remote, checked without installing anything, and a report to share. -->
<script lang="ts">
  import checkCircle from '@phosphor-icons/core/assets/regular/check-circle.svg?raw';
  import info from '@phosphor-icons/core/assets/regular/info.svg?raw';
  import warning from '@phosphor-icons/core/assets/regular/warning.svg?raw';
  import xCircle from '@phosphor-icons/core/assets/regular/x-circle.svg?raw';
  import Banner from '@ui/lib/components/Banner.svelte';
  import Button from '@ui/lib/components/Button.svelte';
  import Icon from '@ui/lib/components/Icon.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import SectionLabel from '@ui/lib/components/SectionLabel.svelte';
  import { phosphorPaths } from '@ui/lib/icons/phosphor';
  import { t } from '@ui/lib/i18n/index.svelte';
  import { CHECK_GROUPS, type CheckEvent, type CheckStatus } from '../lib/backend';
  import { ti } from '../lib/i18n/index.svelte';
  import { actionError, type Install } from '../lib/install.svelte';
  import { actionErrorText, failureText, messageText } from '../lib/messages';

  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  const ICONS: Record<CheckStatus, readonly string[]> = {
    ok: phosphorPaths(checkCircle),
    info: phosphorPaths(info),
    warn: phosphorPaths(warning),
    fail: phosphorPaths(xCircle),
  };
  const baseId = $props.id();
  const groups = $derived(
    CHECK_GROUPS.map((group) => ({
      group,
      checks: install.checks.filter((check) => check.group === group),
    })).filter(({ checks }) => checks.length > 0),
  );
  const error = $derived.by(() => {
    const failed = install.diagnosisError;
    if (failed === null) return null;
    return 'kind' in failed ? failureText(failed).message : actionErrorText(failed);
  });
  let status = $state('');

  /** An info says nothing about good or bad: only the other statuses are named. */
  function value(check: CheckEvent): string | undefined {
    return check.status === 'info' ? undefined : ti(`diagnose.status_${check.status}` as const);
  }

  async function exportReport(): Promise<void> {
    try {
      const path = await install.exportLog(ti('diagnose.file'));
      if (path !== null) status = ti('diagnose.saved', { path });
    } catch (cause) {
      status = ti('log.save_failed', { error: actionErrorText(actionError(cause)) });
    }
  }
</script>

<ScreenTitle title={ti('diagnose.title')} />
<p class="text">{ti('diagnose.intro')}</p>
{#if error}
  <Banner tone="error" message={error} />
{/if}

{#each groups as { group, checks } (group)}
  <SectionLabel id={`${baseId}-${group}`} label={ti(`diagnose.${group}` as const)} />
  <ListGroup labelledby={`${baseId}-${group}`}>
    {#each checks as check (check.id)}
      <ListRow title={messageText(check)} value={value(check)}>
        {#snippet leading()}
          <span class="state {check.status}"><Icon paths={ICONS[check.status]} /></span>
        {/snippet}
      </ListRow>
    {/each}
  </ListGroup>
{/each}

<p class="text" role="status">{install.diagnosing ? ti('diagnose.running') : status}</p>
{#if install.checks.length > 0 && !install.diagnosing}
  <p class="text">{ti('diagnose.report_hint')}</p>
{/if}

<div class="actions">
  {#if install.diagnosing}
    <Button variant="outlined" onclick={() => void install.stopDiagnosis()}>
      {t('actions.cancel')}
    </Button>
  {:else}
    <Button variant="text" onclick={() => install.leaveDiagnostics()}>{t('actions.back')}</Button>
    <Button variant="outlined" disabled={!install.canStart} onclick={() => void install.diagnose()}>
      {ti('diagnose.again')}
    </Button>
    <Button disabled={install.checks.length === 0} onclick={() => void exportReport()}>
      {ti('diagnose.export')}
    </Button>
  {/if}
</div>

<style>
  .text {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
    line-height: 1.5;
    overflow-wrap: anywhere;
  }

  .state {
    display: inline-flex;
    color: var(--text-variant);
  }

  .ok {
    color: var(--live);
  }

  .warn {
    color: var(--warning);
  }

  .fail {
    color: var(--error);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-3);
  }
</style>
