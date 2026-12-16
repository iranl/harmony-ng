<script lang="ts">
  import Dialog from '@ui/lib/components/Dialog.svelte';
  import { onMount, tick } from 'svelte';
  import markDark from './assets/mark-dark.png';
  import mark from './assets/mark.png';
  import { tauriBackend, type Backend } from './lib/backend';
  import { ti } from './lib/i18n/index.svelte';
  import { Install } from './lib/install.svelte';
  import DebugLog from './screens/DebugLog.svelte';
  import DoneScreen from './screens/DoneScreen.svelte';
  import FailedScreen from './screens/FailedScreen.svelte';
  import RunScreen from './screens/RunScreen.svelte';
  import StartScreen from './screens/StartScreen.svelte';

  interface Props {
    backend?: Backend;
    /** The resolved theme, for the mark's light or dark variant. */
    theme?: 'light' | 'dark';
  }

  let { backend = tauriBackend, theme = 'dark' }: Props = $props();

  // svelte-ignore state_referenced_locally
  const install = new Install(backend);
  let main = $state<HTMLElement>();

  onMount(() => {
    void install.load();
    const unlisten = backend.onCloseRequested(() => install.requestClose());
    return () => void unlisten.then((stop) => stop());
  });

  // A new screen moves the focus to its title, so a screen reader reads where it is. The first
  // screen keeps the focus where the window starts it.
  let shownScreen = install.screen;
  $effect(() => {
    if (install.screen === shownScreen) return;
    shownScreen = install.screen;
    void tick().then(() => main?.querySelector<HTMLElement>('h1')?.focus());
  });
</script>

<main bind:this={main}>
  <img class="mark" src={theme === 'dark' ? markDark : mark} alt="" width="56" height="56" />
  {#if install.screen === 'start'}
    <StartScreen {install} />
  {:else if install.screen === 'run'}
    <RunScreen {install} />
  {:else if install.screen === 'done'}
    <DoneScreen {install} />
  {:else}
    <FailedScreen {install} />
  {/if}
  <!-- What the installer does and what the Hub answers, from the first run on. -->
  {#if install.screen !== 'start' || install.log.length > 0}
    <DebugLog {install} />
  {/if}
</main>

<Dialog
  open={install.confirmingStop}
  destructive
  title={ti('stop.title')}
  message={ti('stop.message')}
  confirmLabel={ti('stop.confirm')}
  cancelLabel={ti('stop.keep')}
  onconfirm={() => void install.stop()}
  oncancel={() => install.keepInstalling()}
/>

<style>
  :global(body) {
    margin: 0;
    background: var(--canvas);
    color: var(--text);
    font-family: var(--font-sans);
  }

  main {
    box-sizing: border-box;
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    max-width: 40rem;
    margin: 0 auto;
    padding: var(--space-5) var(--gutter) var(--space-6);
  }

  .mark {
    align-self: flex-start;
  }
</style>
