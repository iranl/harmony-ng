<script lang="ts">
  import Banner from '@ui/lib/components/Banner.svelte';
  import Button from '@ui/lib/components/Button.svelte';
  import ListGroup from '@ui/lib/components/ListGroup.svelte';
  import ListRow from '@ui/lib/components/ListRow.svelte';
  import ScreenTitle from '@ui/lib/components/ScreenTitle.svelte';
  import SectionLabel from '@ui/lib/components/SectionLabel.svelte';
  import SwitchRow from '@ui/lib/components/SwitchRow.svelte';
  import { ti } from '../lib/i18n/index.svelte';
  import type { Install } from '../lib/install.svelte';
  import { actionErrorText } from '../lib/messages';
  import KnownHub from './KnownHub.svelte';
  import NetworkHubs from './NetworkHubs.svelte';
  import StoppedRun from './StoppedRun.svelte';

  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  const python = $derived(install.setup?.python);
  const needsId = $props.id();
</script>

<ScreenTitle title={ti('start.title')} />
<p class="intro">{ti('start.intro')}</p>

<StoppedRun {install} message={ti('start.stopped')} />
<KnownHub {install} />
{#if install.startError}
  <Banner tone="error" message={actionErrorText(install.startError)} />
{/if}
{#if python?.status === 'missing'}
  <Banner tone="error" message={ti('start.python_missing')} />
{:else if python?.status === 'too_old'}
  <Banner tone="error" message={ti('start.python_too_old', { version: python.version })} />
{/if}
<NetworkHubs {install} />

<SectionLabel id={needsId} label={ti('start.needs')} />
<ListGroup labelledby={needsId}>
  <ListRow title={ti('start.need_link')} />
  <ListRow title={ti('start.need_wifi')} />
  <ListRow title={ti('start.need_power')} />
  <!-- The archive's own Python is nothing to have on the computer -->
  {#if python?.status === 'found' && !python.bundled}
    <ListRow title={ti('start.python', { version: python.version })} />
  {/if}
</ListGroup>

<SwitchRow
  label={ti('start.fresh')}
  description={ti('start.fresh_hint')}
  bind:checked={install.startFresh}
/>

{#if install.setup}
  {#if install.script}
    <p class="script">{ti('start.script', { path: install.script })}</p>
    {#if install.scriptPicked}
      <p class="picked">{ti('start.picked')}</p>
    {/if}
  {:else}
    <Banner
      tone="warning"
      message={ti('start.script_missing')}
      action={{ label: ti('start.choose_script'), onclick: () => void install.chooseScript() }}
    />
  {/if}
{/if}

<div class="actions">
  <!-- For a Hub already done: its remotes. -->
  <Button variant="text" onclick={() => install.showRemote()}>{ti('remote.open')}</Button>
  {#if install.script}
    <Button variant="text" onclick={() => void install.chooseScript()}>
      {ti('start.choose_script')}
    </Button>
  {/if}
  <Button
    size="large"
    disabled={!install.canStart}
    loading={install.starting}
    onclick={() => void install.start()}
  >
    {ti('start.begin')}
  </Button>
</div>

<style>
  .intro {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
    line-height: 1.5;
  }

  .picked {
    margin: 0;
    font-size: var(--size-body);
    line-height: 1.5;
  }

  .script {
    margin: 0;
    color: var(--text-variant);
    font-family: var(--font-mono);
    font-size: var(--size-caption);
    overflow-wrap: anywhere;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-3);
  }
</style>
