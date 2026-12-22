<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import Button from '@ui/lib/components/Button.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';
  import { failureText, stepLabel } from '../lib/messages';
  import KnownHub from './KnownHub.svelte';
  import SlowLink from './SlowLink.svelte';

  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  const text = $derived(install.failure ? failureText(install.failure) : null);
  const step = $derived(
    install.failure?.kind === 'step'
      ? ti('failed.step', { step: stepLabel(install.failure.error.step, install.device) })
      : undefined,
  );
  const detail = $derived(install.failure?.kind === 'runner' ? install.failure.detail : null);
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
<SlowLink speed={install.speed} />
<p class="retry-hint">{ti('failed.retry_hint')}</p>
{#if install.device === 'hub'}
  <KnownHub {install} />
{/if}

<div class="actions">
  <Button
    variant="outlined"
    disabled={!install.canStart}
    onclick={() => void install.showDiagnostics()}
  >
    {ti('diagnose.open')}
  </Button>
  <Button
    disabled={!install.canStart}
    loading={install.starting}
    onclick={() => void install.retry()}
  >
    {t('actions.retry')}
  </Button>
</div>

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

  .retry-hint {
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
