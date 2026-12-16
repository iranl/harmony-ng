<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import Button from '@ui/lib/components/Button.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';
  import { ti } from '../lib/i18n/index.svelte';
  import { actionError, type Install } from '../lib/install.svelte';
  import { actionErrorText, failureText, stepLabel } from '../lib/messages';

  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  const text = $derived(install.failure ? failureText(install.failure) : null);
  const step = $derived(
    install.failure?.kind === 'step'
      ? ti('failed.step', { step: stepLabel(install.failure.error.step) })
      : undefined,
  );
  const detail = $derived(install.failure?.kind === 'runner' ? install.failure.detail : null);

  let exportStatus = $state('');

  async function exportLog(): Promise<void> {
    try {
      const path = await install.exportLog(ti('failed.log_file'));
      if (path !== null) exportStatus = ti('failed.log_saved', { path });
    } catch (error) {
      exportStatus = ti('failed.log_failed', { error: actionErrorText(actionError(error)) });
    }
  }
</script>

<ScreenTitle title={ti('failed.title')} subtitle={step} />

{#if text}
  <Banner tone="error" message={text.message} />
  {#if text.hint}
    <p class="hint">{text.hint}</p>
  {/if}
{/if}
{#if detail}
  <p class="detail">{detail}</p>
{/if}
<p class="retry-hint">{ti('failed.retry_hint')}</p>

<div class="actions">
  <Button variant="outlined" onclick={() => void exportLog()}>{ti('failed.export_log')}</Button>
  <Button
    disabled={!install.canStart}
    loading={install.starting}
    onclick={() => void install.start()}
  >
    {t('actions.retry')}
  </Button>
</div>
<p class="export-status" role="status">{exportStatus}</p>

<style>
  .hint {
    margin: 0;
    font-size: var(--size-body);
    line-height: 1.5;
  }

  .detail {
    margin: 0;
    color: var(--text-variant);
    font-family: var(--font-mono);
    font-size: var(--size-caption);
    overflow-wrap: anywhere;
  }

  .retry-hint,
  .export-status {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    overflow-wrap: anywhere;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-3);
  }
</style>
