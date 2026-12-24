<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import Button from '@ui/lib/components/Button.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import SectionLabel from '@ui/lib/components/SectionLabel.svelte';
  import SwitchRow from '@ui/lib/components/SwitchRow.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';
  import { actionErrorText, stepLabel } from '../lib/messages';
  import StoppedRun from './StoppedRun.svelte';

  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  /** What install_remote.py does, in the order of its steps that change the remote. */
  const STEPS = ['root', 'kernel6', 'deploy'] as const;
  const beforeId = $props.id();
  const stepsId = `${beforeId}-steps`;
</script>

<ScreenTitle title={ti('remote.title')} />
<p class="intro">{ti('remote.intro')}</p>

<StoppedRun {install} message={ti('remote.stopped')} />
{#if install.startError}
  <Banner tone="error" message={actionErrorText(install.startError)} />
{/if}

<SectionLabel id={beforeId} label={ti('remote.before')} />
<ListGroup labelledby={beforeId}>
  <!-- Only when a Hub is on USB: some remotes and the Hub share USB ids (046D:C132). -->
  {#if install.hubOnUsb}
    <ListRow title={ti('remote.unplug_hub')} />
  {/if}
  <ListRow title={ti('remote.plug_remote')} subtitle={ti('remote.plug_direct')} />
</ListGroup>

<SectionLabel id={stepsId} label={ti('remote.steps')} />
<ListGroup labelledby={stepsId}>
  {#each STEPS as step (step)}
    <ListRow title={stepLabel(step, 'remote')} subtitle={ti(`remote.${step}_hint`)} />
  {/each}
</ListGroup>
<SwitchRow
  label={ti('backup.skip')}
  description={ti('backup.skip_hint_remote')}
  bind:checked={install.skipBackup}
/>
<p class="intro">{ti('remote.next_remote')}</p>
<p class="intro">{ti('remote.no_answer')}</p>

<div class="actions">
  <Button variant="text" onclick={() => void install.openRemoteGuide()}>
    {ti('remote.guide')}
  </Button>
  <Button
    variant="text"
    disabled={!install.canStart}
    onclick={() => void install.showDiagnostics()}
  >
    {ti('diagnose.open')}
  </Button>
  <Button variant="outlined" onclick={() => install.showStart()}>{t('actions.back')}</Button>
  <Button
    size="large"
    disabled={!install.canStart}
    loading={install.starting}
    onclick={() => void install.startRemote()}
  >
    {ti('remote.start')}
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
