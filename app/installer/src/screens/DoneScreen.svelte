<script lang="ts">
  import Button from '@ui/lib/components/Button.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';
  import type { Remotes } from '../lib/remotes.svelte';

  interface Props {
    install: Install;
    remotes: Remotes;
  }

  let { install, remotes }: Props = $props();

  const hub = $derived(install.result?.hub);
  const backup = $derived(install.result?.backup);
</script>

<ScreenTitle title={ti('done.title')} />

<ListGroup>
  {#if hub}
    <ListRow title={ti('done.address')} value={hub.address} />
  {/if}
  {#if backup}
    <ListRow title={ti('done.backup')} subtitle={ti('done.backup_hint')} />
  {/if}
</ListGroup>
{#if backup}
  <p class="path">{backup}</p>
{/if}

<p class="next">{ti('done.remote_hint')}</p>

<div class="actions">
  <Button variant="outlined" onclick={() => void install.close()}>{t('actions.close')}</Button>
  <Button variant="outlined" onclick={() => remotes.show()}>{ti('remote.open')}</Button>
  {#if hub}
    <Button onclick={() => void install.openWebUi()}>{ti('done.open_web_ui')}</Button>
  {/if}
</div>

<style>
  .next {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
    line-height: 1.5;
  }

  .path {
    margin: 0;
    font-family: var(--font-mono);
    font-size: var(--size-label);
    overflow-wrap: anywhere;
    user-select: text;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-3);
  }
</style>
