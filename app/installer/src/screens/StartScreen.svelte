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
  const usbId = $props.id();
  const remoteId = `${usbId}-remote`;
  const repairId = `${usbId}-repair`;
  const helpId = `${usbId}-help`;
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

<!-- Home: what to install. The Hubs on the network first, each with its way in. -->
<SectionLabel id={usbId} label={ti('start.usb')} />
<ListGroup labelledby={usbId}>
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
<SwitchRow
  label={ti('start.uboot_ng')}
  description={ti('start.uboot_ng_hint')}
  bind:checked={install.ubootNg}
/>
<SwitchRow
  label={ti('backup.skip')}
  description={ti('backup.skip_hint_hub')}
  bind:checked={install.skipBackup}
/>
<div class="actions">
  <Button
    size="large"
    disabled={!install.canStart}
    loading={install.starting}
    onclick={() => void install.start()}
  >
    {ti('start.begin')}
  </Button>
</div>

<!-- A remote, also for a Hub installed before. -->
<SectionLabel id={remoteId} label={ti('start.remote')} />
<ListGroup labelledby={remoteId}>
  <ListRow title={ti('start.remote_hint')}>
    {#snippet trailing()}
      <Button variant="outlined" size="small" onclick={() => void install.showRemote()}>
        {ti('remote.open')}
      </Button>
    {/snippet}
  </ListRow>
</ListGroup>

<!-- A Hub with USB recovery (U-Boot-NG) that no longer starts. -->
<SectionLabel id={repairId} label={ti('start.repair')} />
<ListGroup labelledby={repairId}>
  <ListRow title={ti('start.repair_hint')}>
    {#snippet trailing()}
      <Button variant="outlined" size="small" onclick={() => install.showRecovery()}>
        {ti('recovery.open')}
      </Button>
    {/snippet}
  </ListRow>
</ListGroup>

<SectionLabel id={helpId} label={ti('diagnose.help')} />
<ListGroup labelledby={helpId}>
  <ListRow title={ti('diagnose.hint')}>
    {#snippet trailing()}
      <Button
        variant="outlined"
        size="small"
        disabled={!install.canStart}
        onclick={() => void install.showDiagnostics()}
      >
        {ti('diagnose.open')}
      </Button>
    {/snippet}
  </ListRow>
</ListGroup>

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

{#if install.script}
  <div class="actions">
    <Button variant="text" onclick={() => void install.chooseScript()}>
      {ti('start.choose_script')}
    </Button>
  </div>
{/if}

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
