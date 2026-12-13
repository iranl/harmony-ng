<script lang="ts">
  import type { Snippet } from 'svelte';
  import Button from './Button.svelte';
  import Scrim from './Scrim.svelte';
  import { trapFocus } from './focus-trap';
  import { lockScroll } from './scroll-lock';

  interface BaseProps {
    /** Whether the dialog is on screen. */
    open: boolean;
    /** The question, shown as the dialog title and used as its accessible name. */
    title: string;
    /** One line explaining the consequence. Kept out of the title. */
    message?: string;
    /** Paints the confirm button on the power container for a destructive action. */
    destructive?: boolean;
    confirmLabel: string;
    /** Keeps the confirm button off until the question is answered (a word to type). */
    confirmDisabled?: boolean;
    onconfirm: () => void;
    oncancel: () => void;
    children?: Snippet;
  }

  /**
   * A confirm dialog renders a cancel button and gives it the focus, so its label is required;
   * an alert has a single acknowledgement button instead of a cancel/confirm pair.
   */
  type Props = BaseProps &
    ({ variant?: 'confirm'; cancelLabel: string } | { variant: 'alert'; cancelLabel?: never });

  let {
    open,
    title,
    message,
    variant = 'confirm',
    destructive = false,
    confirmLabel,
    confirmDisabled = false,
    cancelLabel,
    onconfirm,
    oncancel,
    children,
  }: Props = $props();

  const id = $props.id();
  const titleId = `${id}-title`;
  const messageId = `${id}-message`;
  let panel = $state<HTMLDivElement>();

  const isAlert = $derived(variant === 'alert' || destructive);
  const showCancel = $derived(variant === 'confirm');

  $effect(() => {
    if (!open || !panel) return;
    const trap = trapFocus(panel);
    return () => trap.release();
  });

  $effect(() => {
    if (!open) return;
    return lockScroll();
  });

  function onkeydown(event: KeyboardEvent): void {
    if (event.key !== 'Escape') return;
    event.stopPropagation();
    oncancel();
  }
</script>

{#if open}
  <div class="dialog-layer">
    <Scrim />
    <div
      class="panel"
      role={isAlert ? 'alertdialog' : 'dialog'}
      aria-modal="true"
      aria-labelledby={titleId}
      aria-describedby={message ? messageId : undefined}
      tabindex="-1"
      bind:this={panel}
      {onkeydown}
    >
      <h2 id={titleId}>{title}</h2>
      {#if message}<p id={messageId} class="message">{message}</p>{/if}
      {#if children}<div class="content">{@render children()}</div>{/if}
      <div class="actions">
        {#if showCancel}
          <Button variant="tonal" onclick={oncancel}>{cancelLabel}</Button>
        {/if}
        <Button
          variant={destructive ? 'power' : 'filled'}
          disabled={confirmDisabled}
          onclick={onconfirm}
        >
          {confirmLabel}
        </Button>
      </div>
    </div>
  </div>
{/if}

<style>
  .dialog-layer {
    position: fixed;
    inset: 0;
    z-index: 50;
    display: flex;
    align-items: center;
    justify-content: center;
    padding: var(--space-6) var(--gutter);
  }

  .panel {
    position: relative;
    width: min(560px, 100%);
    max-height: 90dvh;
    overflow-y: auto;
    padding: var(--space-5);
    background: var(--card);
    color: var(--text);
    border-radius: var(--radius-sheet);
    box-shadow: var(--shadow-overlay);
    font-family: var(--font-sans);
    animation: dialog-in var(--dur-medium) var(--ease-standard);
  }

  .panel:focus-visible {
    outline: none;
  }

  h2 {
    margin: 0;
    font-size: var(--size-sheet-title);
    font-weight: 500;
    line-height: 1.3;
  }

  .message {
    margin: var(--space-2) 0 0;
    font-size: var(--size-body);
    line-height: 1.5;
    color: var(--text-variant);
  }

  .content {
    margin-top: var(--space-3);
    font-size: var(--size-body);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-3);
    margin-top: var(--space-5);
  }

  @media (max-width: 439px) {
    .actions {
      flex-direction: column-reverse;
    }
  }

  @keyframes dialog-in {
    from {
      opacity: 0;
      transform: scale(0.96);
    }
    to {
      opacity: 1;
      transform: scale(1);
    }
  }
</style>
