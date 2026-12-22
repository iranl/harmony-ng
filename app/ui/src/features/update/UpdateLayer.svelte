<script lang="ts">
  import { untrack } from 'svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import { trapFocus } from '../../lib/components/focus-trap';
  import Progress from '../../lib/components/Progress.svelte';
  import Scrim from '../../lib/components/Scrim.svelte';
  import { lockScroll } from '../../lib/components/scroll-lock';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import type { HubUpdate } from './hub-update.svelte';

  /**
   * The app-wide part of a Hub update (docs/UI_INVENTORY.md 2.2.03, 16.18): the question before
   * an install, and the overlay that blocks the app while the Hub installs, restarts and comes
   * back. It reads the update state on every connection and update event, and every few seconds
   * while it follows one. After the first read it has the Hub check when its last check is old.
   */
  interface Props {
    hub: Pick<HubStore, 'connection' | 'resyncCount' | 'updateState'>;
    update: HubUpdate;
    pollMs?: number;
  }

  let { hub, update, pollMs = 3000 }: Props = $props();

  const id = $props.id();
  let panel = $state<HTMLDivElement>();

  // On every connection (start, after a restart, another Hub), resync and pushed update state.
  $effect(() => {
    void hub.resyncCount;
    void hub.updateState;
    if (hub.connection === 'connected')
      untrack(() => void update.read().then(() => update.checkIfStale()));
  });

  // A pushed `restarting` can be over before the next read.
  $effect(() => {
    const event = hub.updateState;
    if (event) untrack(() => update.pushed(event));
  });

  // A short services restart only reconnects; a long one leaves the Hub out of reach.
  $effect(() => {
    if (update.following && (hub.connection === 'connecting' || hub.connection === 'unreachable'))
      untrack(() => update.connectionLost());
  });

  // The pushed state carries no output line, and a Hub from before update_state pushes nothing.
  $effect(() => {
    if (!update.following) return;
    const timer = setInterval(() => {
      update.tick(hub.connection === 'unauthorized');
      if (hub.connection === 'connected') void update.read();
    }, pollMs);
    return () => clearInterval(timer);
  });

  // With sign-in on, the session ends with the restart: the sign-in card must stay usable.
  const blocking = $derived(update.following && hub.connection !== 'unauthorized');
  const phase = $derived(hub.connection !== 'connected' ? 3 : update.restarted ? 2 : 1);
  const phaseText = $derived(
    t(
      phase === 3 ? 'update.reconnecting' : phase === 2 ? 'update.restarting' : 'update.installing',
    ),
  );

  $effect(() => {
    if (!blocking || !panel) return;
    const trap = trapFocus(panel);
    const unlock = lockScroll();
    return () => {
      trap.release();
      unlock();
    };
  });
</script>

<Dialog
  open={update.pendingInstall !== null}
  title={t('update.confirm_title')}
  message={t('update.confirm_message')}
  confirmLabel={t('update.install')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void update.confirmInstall()}
  oncancel={() => update.cancelInstall()}
/>

{#if blocking}
  <div class="update-layer">
    <Scrim />
    <div
      class="panel"
      role="alertdialog"
      aria-modal="true"
      aria-labelledby="{id}-title"
      aria-describedby="{id}-text"
      tabindex="-1"
      bind:this={panel}
    >
      <h2 id="{id}-title">{t('update.overlay_title')}</h2>
      <Progress variant="stepped" label={phaseText} value={phase} max={3} />
      <p id="{id}-text" class="text" role="status">{phaseText}</p>
      {#if phase === 1 && update.step}
        <p class="step">{update.step}</p>
      {/if}
      <p class="note">{t('update.overlay_note')}</p>
    </div>
  </div>
{/if}

<style>
  .update-layer {
    position: fixed;
    inset: 0;
    z-index: 60;
    display: flex;
    align-items: center;
    justify-content: center;
    padding: var(--space-6) var(--gutter);
  }

  .panel {
    position: relative;
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    width: min(480px, 100%);
    padding: var(--space-5);
    border-radius: var(--radius-sheet);
    background: var(--card);
    color: var(--text);
    box-shadow: var(--shadow-overlay);
    font-family: var(--font-sans);
  }

  .panel:focus-visible {
    outline: none;
  }

  h2 {
    margin: 0;
    font-size: var(--size-sheet-title);
    font-weight: 500;
  }

  .text,
  .note,
  .step {
    margin: 0;
    line-height: 1.4;
  }

  .text {
    font-size: var(--size-body);
  }

  .step {
    overflow-wrap: anywhere;
    color: var(--text-variant);
    font-family: var(--font-mono);
    font-size: var(--size-caption);
  }

  .note {
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
