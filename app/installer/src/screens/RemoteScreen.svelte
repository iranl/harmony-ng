<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import Button from '@ui/lib/components/Button.svelte';
  import CodeBlock from '@ui/lib/components/CodeBlock.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import SectionLabel from '@ui/lib/components/SectionLabel.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';
  import { REMOTE_TOOLS } from '../lib/backend';
  import { ti } from '../lib/i18n/index.svelte';
  import { actionErrorText } from '../lib/messages';
  import type { Remotes } from '../lib/remotes.svelte';

  interface Props {
    remotes: Remotes;
  }

  let { remotes }: Props = $props();

  const beforeId = $props.id();
  const stepsId = `${beforeId}-steps`;
  const opened = $derived(remotes.opened);
</script>

<ScreenTitle title={ti('remote.title')} />
<p class="intro">{ti('remote.intro')}</p>

<SectionLabel id={beforeId} label={ti('remote.before')} />
<ListGroup labelledby={beforeId}>
  <ListRow title={ti('remote.unplug_hub')} />
  <ListRow title={ti('remote.plug_remote')} />
</ListGroup>

<SectionLabel id={stepsId} label={ti('remote.steps')} />
<ListGroup labelledby={stepsId}>
  {#each REMOTE_TOOLS as tool (tool)}
    <ListRow title={ti(`remote.${tool}`)} subtitle={ti(`remote.${tool}_hint`)}>
      {#snippet trailing()}
        <Button
          variant="outlined"
          size="small"
          aria-label={ti('remote.run_step', { step: ti(`remote.${tool}`) })}
          disabled={remotes.opening !== null && remotes.opening !== tool}
          loading={remotes.opening === tool}
          onclick={() => void remotes.open(tool)}
        >
          {ti('remote.run')}
        </Button>
      {/snippet}
    </ListRow>
  {/each}
</ListGroup>
<p class="intro">{ti('remote.next_remote')}</p>
<p class="intro">{ti('remote.no_answer')}</p>

{#if remotes.error}
  <Banner tone="error" message={actionErrorText(remotes.error)} />
{/if}
{#if opened?.how.kind === 'terminal'}
  <Banner message={ti('remote.opened', { step: ti(`remote.${opened.tool}`) })} />
{:else if opened?.how.kind === 'manual'}
  <Banner tone="warning" message={ti('remote.manual')} />
  {#if opened.how.detail}
    <p class="detail">{ti('remote.manual_detail', { detail: opened.how.detail })}</p>
  {/if}
  <CodeBlock label={ti('remote.command')} text={opened.how.command} />
{/if}

<div class="actions">
  <Button variant="text" onclick={() => void remotes.openGuide()}>{ti('remote.guide')}</Button>
  <Button variant="outlined" onclick={() => remotes.hide()}>{t('actions.back')}</Button>
</div>

<style>
  .intro,
  .detail {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
    line-height: 1.5;
  }

  .detail {
    overflow-wrap: anywhere;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-3);
  }
</style>
