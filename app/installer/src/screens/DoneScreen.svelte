<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import Button from '@ui/lib/components/Button.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';

  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  const hub = $derived(install.result?.hub);
  const remote = $derived(install.result?.remote);
  const backup = $derived(install.result?.backup);
  const noWayBack = $derived(install.result?.rollback === 'none');
</script>

{#if install.device === 'recovery'}
  <!-- a repaired screen remote comes back with its address, a Hub with none or its own -->
  <ScreenTitle title={ti(remote ? 'done.recovery_remote_title' : 'done.recovery_title')} />
  {#if hub}
    <ListGroup>
      <ListRow title={ti('done.address')} value={hub.address} />
    </ListGroup>
  {/if}
  <p class="next">{ti(remote ? 'done.recovery_remote_hint' : 'done.recovery_hint')}</p>
  <div class="actions">
    <Button variant="outlined" onclick={() => void install.close()}>{t('actions.close')}</Button>
  </div>
{:else if install.device === 'remote'}
  <ScreenTitle title={ti('done.remote_title')} />
  {#if noWayBack}
    <Banner tone="warning" message={ti('done.no_rollback_remote')} />
  {/if}
  <ListGroup>
    {#if remote?.version}
      <ListRow title={ti('done.remote_ui')} value={remote.version} />
    {/if}
    {#if remote?.paired}
      <ListRow title={ti('done.paired')} />
    {:else}
      <ListRow title={ti('done.unpaired')} subtitle={ti('done.unpaired_hint')} />
    {/if}
    {#if backup}
      <ListRow title={ti('done.remote_backup')} subtitle={ti('done.remote_backup_hint')} />
    {/if}
  </ListGroup>
  {#if backup}
    <p class="path">{backup}</p>
  {/if}
  <p class="next">{ti('done.another_hint')}</p>
  <div class="actions">
    <Button variant="outlined" onclick={() => void install.close()}>{ti('done.finish')}</Button>
    <Button onclick={() => void install.showRemote()}>{ti('done.another')}</Button>
  </div>
{:else}
  <ScreenTitle title={ti('done.title')} />
  {#if noWayBack}
    <Banner tone="warning" message={ti('done.no_rollback')} />
  {/if}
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
    <Button variant="outlined" onclick={() => void install.showRemote()}>
      {ti('remote.open')}
    </Button>
    {#if hub}
      <Button onclick={() => void install.openWebUi()}>{ti('done.open_web_ui')}</Button>
    {/if}
  </div>
{/if}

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
