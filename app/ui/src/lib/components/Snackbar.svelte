<script lang="ts">
  import Button from './Button.svelte';
  import { snackbar as defaultService, type SnackbarService } from './snackbar.svelte.js';

  interface Props {
    /** Text of the dismiss button. */
    dismissLabel: string;
    /** The queue to render. Defaults to the application snackbar service. */
    service?: SnackbarService;
  }

  let { dismissLabel, service = defaultService }: Props = $props();

  const current = $derived(service.current);
  let surface = $state<HTMLDivElement>();
  let hovering = $state(false);
  let focusWithin = $state(false);

  // A snackbar must not vanish while it is being read, hovered or focused (WCAG 2.2.1).
  $effect(() => {
    if (!current) return;
    if (hovering || focusWithin) service.pause();
    else service.resume();
  });

  $effect(() => {
    if (current) return;
    hovering = false;
    focusWithin = false;
  });

  function onpointerenter(): void {
    hovering = true;
  }

  function onpointerleave(): void {
    hovering = false;
  }

  function onfocusin(): void {
    focusWithin = true;
  }

  function onfocusout(event: FocusEvent): void {
    const next = event.relatedTarget;
    if (next instanceof Node && surface?.contains(next)) return;
    focusWithin = false;
  }

  function runAction(): void {
    const item = current;
    if (!item?.action) return;
    try {
      item.action.onclick();
    } finally {
      service.dismiss(item.id);
    }
  }

  function dismiss(): void {
    const item = current;
    if (item) service.dismiss(item.id);
  }
</script>

<div class="snackbar" role="status" aria-live="polite" aria-atomic="true">
  {#if current}
    <div
      class="surface"
      role="group"
      bind:this={surface}
      {onpointerenter}
      {onpointerleave}
      {onfocusin}
      {onfocusout}
    >
      <span class="message">{current.message}</span>
      {#if current.action}
        <Button variant="inverse" onclick={runAction}>{current.action.label}</Button>
      {/if}
      <Button variant="inverse" onclick={dismiss}>{dismissLabel}</Button>
    </div>
  {/if}
</div>

<style>
  .snackbar {
    position: fixed;
    z-index: 60;
    right: var(--gutter);
    bottom: calc(var(--space-4) + env(safe-area-inset-bottom, 0px));
    left: var(--gutter);
    display: flex;
    justify-content: center;
    pointer-events: none;
  }

  .surface {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    width: min(560px, 100%);
    padding: var(--space-3) var(--space-4);
    border-radius: var(--radius-key);
    background: var(--inverse);
    color: var(--on-inverse);
    box-shadow: var(--shadow-overlay);
    font-family: var(--font-sans);
    font-size: var(--size-body);
    pointer-events: auto;
  }

  .message {
    flex: 1;
    min-width: 0;
  }
</style>
