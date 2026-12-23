<script lang="ts">
  import Dialog from '@ui/lib/components/Dialog.svelte';
  import { initTheme, type ThemeStore } from '@ui/lib/design/theme.svelte';
  import { onMount, tick, untrack } from 'svelte';
  // The project's logo, as the README shows it: dark letters for a light theme, light for a dark one.
  import logo from '../../../docs/images/logo.png';
  import logoDark from '../../../docs/images/logo_dark.png';
  import { tauriBackend, type Backend } from './lib/backend';
  import { ti } from './lib/i18n/index.svelte';
  import { Install } from './lib/install.svelte';
  import DebugLog from './screens/DebugLog.svelte';
  import DiagnoseScreen from './screens/DiagnoseScreen.svelte';
  import DoneScreen from './screens/DoneScreen.svelte';
  import FailedScreen from './screens/FailedScreen.svelte';
  import RecoveryScreen from './screens/RecoveryScreen.svelte';
  import RemoteScreen from './screens/RemoteScreen.svelte';
  import RunScreen from './screens/RunScreen.svelte';
  import StartScreen from './screens/StartScreen.svelte';
  import ThemeChoice from './screens/ThemeChoice.svelte';

  interface Props {
    backend?: Backend;
    /** The web app's theme: the user's choice, and the resolved theme for the logo's variant. */
    theme?: Pick<ThemeStore, 'preference' | 'resolved' | 'setPreference'>;
  }

  let { backend = tauriBackend, theme = initTheme() }: Props = $props();

  // svelte-ignore state_referenced_locally
  const install = new Install(backend);
  let screenArea = $state<HTMLElement>();
  // From the first run on: the screens a run starts from show no empty log before it.
  const showLog = $derived(
    (install.screen !== 'start' && install.screen !== 'remote' && install.screen !== 'recovery') ||
      install.log.length > 0,
  );

  onMount(() => {
    void install.load();
    const unlisten = backend.onCloseRequested(() => install.requestClose());
    return () => void unlisten.then((stop) => stop());
  });

  // A new screen moves the focus to its title, so a screen reader reads where it is. The first
  // screen keeps the focus where the window starts it.
  let shownScreen = untrack(() => install.screen);
  $effect(() => {
    if (install.screen === shownScreen) return;
    shownScreen = install.screen;
    void tick().then(() => screenArea?.querySelector<HTMLElement>('h1')?.focus());
  });
</script>

<main class:with-log={showLog}>
  <div class="screen" bind:this={screenArea}>
    <header class="top">
      <img
        class="logo"
        src={theme.resolved === 'dark' ? logoDark : logo}
        alt="Harmony-NG"
        width="1262"
        height="256"
      />
      <ThemeChoice {theme} />
    </header>
    {#if install.screen === 'remote'}
      <RemoteScreen {install} />
    {:else if install.screen === 'recovery'}
      <RecoveryScreen {install} />
    {:else if install.screen === 'start'}
      <StartScreen {install} />
    {:else if install.screen === 'run'}
      <RunScreen {install} />
    {:else if install.screen === 'done'}
      <DoneScreen {install} />
    {:else if install.screen === 'diagnose'}
      <DiagnoseScreen {install} />
    {:else}
      <FailedScreen {install} />
    {/if}
  </div>
  <!-- What the installer does and what the Hub answers, from the first run on: beside the steps
  in a wide window, under them in a narrow one. -->
  {#if showLog}
    <div class="log">
      <DebugLog {install} />
    </div>
  {/if}
</main>

<Dialog
  open={install.confirmingStop}
  destructive
  title={ti('stop.title')}
  message={ti(
    install.uncut
      ? install.device === 'remote'
        ? 'stop.message_uncut_remote'
        : 'stop.message_uncut'
      : install.device === 'remote'
        ? install.stopKills
          ? 'stop.message_kill_remote'
          : 'stop.message_remote'
        : install.stopKills
          ? 'stop.message_kill'
          : 'stop.message',
  )}
  confirmLabel={ti(install.uncut ? 'stop.confirm_uncut' : 'stop.confirm')}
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
    display: grid;
    gap: var(--space-5);
    max-width: 40rem;
    margin: 0 auto;
    padding: var(--space-5) var(--gutter) var(--space-6);
  }

  .screen {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    min-width: 0;
  }

  .top {
    display: flex;
    flex-wrap: wrap;
    justify-content: space-between;
    align-items: center;
    gap: var(--space-3);
  }

  /* The wordmark at a header's height; its width follows. */
  .logo {
    height: 2rem;
    width: auto;
  }

  @media (min-width: 60rem) {
    /* The steps keep a reading width; the log takes the rest of the window, however large, so the
    tools' long lines do not wrap. */
    main.with-log {
      grid-template-columns: minmax(0, 30rem) minmax(0, 1fr);
      max-width: none;
    }

    /* The log stays in view while the steps scroll. */
    .log {
      position: sticky;
      top: var(--space-5);
      align-self: start;
      --debug-log-height: calc(100vh - 16rem);
    }
  }
</style>
