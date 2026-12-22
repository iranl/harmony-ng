<script lang="ts">
  import type { Snippet } from 'svelte';
  import IconButton from './IconButton.svelte';
  import Scrim from './Scrim.svelte';
  import { getFocusableElements, trapFocus } from './focus-trap';
  import { lockScroll } from './scroll-lock';

  interface Props {
    /** Whether the sheet is on screen. */
    open: boolean;
    /** The sheet title, shown as its heading and used as its accessible name. */
    title: string;
    /** Name of the close button in the header: the way out without Escape or a scrim tap. */
    closeLabel: string;
    /** Called when the close button or the scrim is clicked, or Escape is pressed. */
    onclose: () => void;
    children?: Snippet;
  }

  let { open, title, closeLabel, onclose, children }: Props = $props();

  const titleId = $props.id();
  let panel = $state<HTMLDivElement>();
  let body = $state<HTMLDivElement>();

  $effect(() => {
    if (!open || !panel) return;
    // Start on the sheet's content; the close button takes the focus only when there is none.
    const trap = trapFocus(panel, { initialFocus: body ? getFocusableElements(body)[0] : null });
    return () => trap.release();
  });

  $effect(() => {
    if (!open) return;
    return lockScroll();
  });

  function onkeydown(event: KeyboardEvent): void {
    if (event.key !== 'Escape') return;
    event.stopPropagation();
    onclose();
  }
</script>

{#snippet closeIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true">
    <path d="M6 6l12 12M18 6L6 18" stroke-linecap="round" />
  </svg>
{/snippet}

{#if open}
  <div class="sheet-layer">
    <Scrim onclick={onclose} />
    <div
      class="panel"
      role="dialog"
      aria-modal="true"
      aria-labelledby={titleId}
      tabindex="-1"
      bind:this={panel}
      {onkeydown}
    >
      <div class="handle" aria-hidden="true"></div>
      <header class="head">
        <h2 id={titleId}>{title}</h2>
        <IconButton
          class="close"
          variant="ghost"
          aria-label={closeLabel}
          icon={closeIcon}
          onclick={onclose}
        />
      </header>
      <div class="body" bind:this={body}>
        {#if children}{@render children()}{/if}
      </div>
    </div>
  </div>
{/if}

<style>
  .sheet-layer {
    position: fixed;
    inset: 0;
    z-index: 40;
    display: flex;
    align-items: flex-end;
    justify-content: center;
  }

  .panel {
    position: relative;
    display: flex;
    flex-direction: column;
    width: 100%;
    max-height: min(90dvh, 720px);
    background: var(--card);
    color: var(--text);
    border-radius: var(--radius-sheet) var(--radius-sheet) 0 0;
    box-shadow: var(--shadow-overlay);
    padding-bottom: env(safe-area-inset-bottom, 0);
    animation: sheet-rise var(--dur-medium) var(--ease-emphasized);
  }

  .panel:focus-visible {
    outline: none;
  }

  .handle {
    flex: none;
    width: 32px;
    height: 4px;
    margin: var(--space-3) auto 0;
    border-radius: var(--radius-full);
    background: var(--outline);
  }

  .head {
    flex: none;
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
    padding: var(--space-4) var(--space-2) var(--space-2) var(--gutter);
  }

  h2 {
    margin: 0;
    font-family: var(--font-sans);
    font-size: var(--size-sheet-title);
    font-weight: 500;
    line-height: 1.3;
  }

  .body {
    overflow-y: auto;
    padding: 0 var(--gutter) calc(var(--space-5) + env(safe-area-inset-bottom, 0px));
    font-family: var(--font-sans);
    font-size: var(--size-body);
    line-height: 1.5;
  }

  /* Window classes of docs/UI_DESIGN.md section 6.1: a phone in landscape keeps the bottom sheet. */
  @media (min-width: 840px) and (min-height: 480px) {
    .sheet-layer {
      align-items: center;
      padding: var(--space-6) var(--gutter);
    }

    .panel {
      max-width: 560px;
      max-height: min(90dvh, 800px);
      border-radius: var(--radius-sheet);
      padding-bottom: 0;
    }

    .handle {
      display: none;
    }

    .head {
      padding-top: var(--space-5);
    }

    .body {
      padding-bottom: var(--space-5);
    }
  }

  @keyframes sheet-rise {
    from {
      opacity: 0;
      transform: translateY(24px);
    }
    to {
      opacity: 1;
      transform: translateY(0);
    }
  }
</style>
