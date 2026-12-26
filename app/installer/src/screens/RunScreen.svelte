<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import Button from '@ui/lib/components/Button.svelte';
  import Progress from '@ui/lib/components/Progress.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';
  import { actionErrorText, messageText, stepLabel } from '../lib/messages';
  import PromptSheet from './PromptSheet.svelte';
  import SlowLink from './SlowLink.svelte';
  import StepList from './StepList.svelte';

  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  const running = $derived(install.steps.find((step) => step.state === 'running'));
  /** The step under way, else the last one that moved. */
  const current = $derived(running ?? install.steps.findLast((step) => step.state !== 'waiting'));
  const stoppingKey = $derived(
    install.uncut
      ? 'run.stopping_uncut'
      : install.stopping === 'quit'
        ? install.stoppingAtOnce
          ? 'run.stopping_quit_kill'
          : 'run.stopping_quit'
        : install.stoppingAtOnce
          ? 'run.stopping_kill'
          : 'run.stopping',
  );
  /** What a screen reader hears when a step moves. */
  const announcement = $derived(
    current
      ? `${stepLabel(current.id, install.device)}: ${(current.text && messageText(current.text)) || ti(`status.${current.state}` as const)}`
      : '',
  );
</script>

<ScreenTitle title={ti(install.device === 'recovery' ? 'run.title_recovery' : 'run.title')} />
<Progress
  variant="stepped"
  value={install.finishedSteps}
  max={install.steps.length}
  label={ti('steps.label')}
/>
{#if install.stopping}
  <!-- A stop can take a minute or more: say why the window has not moved on yet. -->
  <Banner message={ti(stoppingKey)} />
{:else if install.uncut}
  <Banner
    tone="warning"
    message={ti(install.device === 'remote' ? 'run.uncut_remote' : 'run.uncut')}
  />
{:else if install.writingHub}
  <Banner
    tone="warning"
    message={ti(install.device === 'remote' ? 'run.writing_remote' : 'run.writing')}
  />
{/if}

<SlowLink speed={install.speed} />

<StepList steps={install.steps} device={install.device} clock={() => install.now()} />

<div class="actions">
  {#if install.canSkipBackup}
    <Button
      variant="outlined"
      loading={install.skipping}
      disabled={install.skipping || install.stopping !== null}
      onclick={() => void install.skipRunningBackup()}
    >
      {ti('backup.skip')}
    </Button>
  {/if}
  <Button
    variant="outlined"
    loading={install.stopping !== null}
    disabled={install.stopping !== null}
    onclick={() => install.requestStop()}
  >
    {t('actions.cancel')}
  </Button>
</div>

<p class="announcer" aria-live="polite">{announcement}</p>

{#if install.prompt}
  <PromptSheet
    prompt={install.prompt}
    title={running ? stepLabel(running.id, install.device) : ti('run.title')}
    error={install.promptError ? actionErrorText(install.promptError) : null}
    onreply={(reply) => void install.reply(reply)}
  />
{/if}

<style>
  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-3);
  }

  /* Read by screen readers, not shown. */
  .announcer {
    position: absolute;
    width: 1px;
    height: 1px;
    margin: -1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
</style>
