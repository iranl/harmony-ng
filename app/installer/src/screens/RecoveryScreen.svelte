<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import Button from '@ui/lib/components/Button.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import SectionLabel from '@ui/lib/components/SectionLabel.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';
  import { actionErrorText, stepLabel } from '../lib/messages';
  import StoppedRun from './StoppedRun.svelte';

  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  /** What the repair does after it finds the Hub. */
  const STEPS = ['kernel6', 'verify'] as const;
  const beforeId = $props.id();
  const stepsId = `${beforeId}-steps`;
</script>

<ScreenTitle title={ti('recovery.title')} />
<p class="intro">{ti('recovery.intro')}</p>

<StoppedRun {install} message={ti('recovery.stopped')} />
{#if install.startError}
  <Banner tone="error" message={actionErrorText(install.startError)} />
{/if}

<SectionLabel id={beforeId} label={ti('recovery.before')} />
<ListGroup labelledby={beforeId}>
  <ListRow title={ti('recovery.enter')} />
  <ListRow title={ti('recovery.auto')} />
  <ListRow title={ti('recovery.pro')} />
  <ListRow title={ti('recovery.remote')} />
</ListGroup>

<SectionLabel id={stepsId} label={ti('recovery.steps')} />
<ListGroup labelledby={stepsId}>
  {#each STEPS as step (step)}
    <ListRow title={stepLabel(step, 'recovery')} subtitle={ti(`recovery.${step}_hint`)} />
  {/each}
</ListGroup>

<div class="actions">
  <Button variant="outlined" onclick={() => install.showStart()}>{t('actions.back')}</Button>
  <Button
    size="large"
    disabled={!install.canStart}
    loading={install.starting}
    onclick={() => void install.startRecovery()}
  >
    {ti('recovery.start')}
  </Button>
</div>

<style>
  .intro {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
    line-height: 1.5;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-3);
  }
</style>
