<script lang="ts">
  import { tick, untrack } from 'svelte';
  import Button from './Button.svelte';
  import { FOCUS_TRAP_COMPANION } from './focus-trap';
  import { appSnackbar, type SnackbarService } from './snackbar.svelte.js';

  interface Props {
    /** Text of the dismiss button. */
    dismissLabel: string;
    /** The queue to render. Defaults to the app's queue, {@link appSnackbar}. */
    service?: SnackbarService;
  }

  let { dismissLabel, service = appSnackbar() }: Props = $props();

  const current = $derived(service.current);
  const currentId = $derived(current?.id ?? null);
  const currentMessage = $derived(current?.message ?? '');

  // The live region's text. A next snackbar with the same message would change nothing in the
  // region, so nothing would be announced: clear it first. A frame callback runs before that
  // frame's layout, so wait two frames, as the Banner does: the empty region is then rendered.
  let liveText = $state('');

  $effect(() => {
    const id = currentId;
    const message = currentMessage;
    if (id === null) {
      liveText = '';
      return;
    }
    if (untrack(() => liveText) !== message) {
      liveText = message;
      return;
    }
    liveText = '';
    let frame = requestAnimationFrame(() => {
      frame = requestAnimationFrame(() => (liveText = message));
    });
    return () => cancelAnimationFrame(frame);
  });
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

  /** Where the keyboard came from, to go back there when the focused snackbar goes away. */
  let focusOrigin: HTMLElement | null = null;

  function onfocusin(event: FocusEvent): void {
    if (!focusWithin) {
      const from = event.relatedTarget;
      focusOrigin = from instanceof HTMLElement && !surface?.contains(from) ? from : null;
    }
    focusWithin = true;
  }

  async function restoreFocus(): Promise<void> {
    const origin = focusOrigin;
    await tick();
    const active = document.activeElement;
    if (active && active !== document.body && active.isConnected) return;
    if (origin?.isConnected) origin.focus();
    focusOrigin = null;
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
      void restoreFocus();
    }
  }

  function dismiss(): void {
    const item = current;
    if (!item) return;
    service.dismiss(item.id);
    void restoreFocus();
  }
</script>

<!--
  The surface stays mounted so its live region exists before a message arrives. Only the message
  is the live region: the buttons' labels are not part of the announcement. Open sheets and dialogs
  let the focus into this region (FOCUS_TRAP_COMPANION), so its action stays reachable.
-->
<div
  class="snackbar"
  style:--snackbar-clearance={service.clearance > 0
    ? `calc(${service.clearance}px + var(--snackbar-bar-rest, 0px))`
    : '0px'}
  {...{ [FOCUS_TRAP_COMPANION]: '' }}
>
  <div
    class="surface"
    class:idle={!current}
    role={current ? 'group' : undefined}
    bind:this={surface}
    {onpointerenter}
    {onpointerleave}
    {onfocusin}
    {onfocusout}
  >
    <span class="message" role="status" aria-live="polite" aria-atomic="true">
      {liveText}
    </span>
    {#if current}
      <div class="actions">
        {#if current.action}
          <Button variant="inverse" onclick={runAction}>{current.action.label}</Button>
        {/if}
        <Button variant="inverse" onclick={dismiss}>{dismissLabel}</Button>
      </div>
    {/if}
  </div>
</div>

<style>
  .snackbar {
    position: fixed;
    z-index: 60;
    /* The host keeps it off its bars: --snackbar-inset-left for a rail, --snackbar-inset-bottom for
       a bottom bar, whose height already covers the safe area. A Save bar sticks above that bar:
       --snackbar-clearance keeps the snackbar off it too (keepSnackbarAbove), also at the end of
       the page, where the bar rests --snackbar-bar-rest higher than while it is stuck. */
    right: var(--gutter);
    bottom: calc(
      var(--space-4) + max(var(--snackbar-inset-bottom, 0px), env(safe-area-inset-bottom, 0px)) +
        var(--snackbar-clearance)
    );
    left: calc(var(--gutter) + var(--snackbar-inset-left, 0px));
    display: flex;
    justify-content: center;
    pointer-events: none;
  }

  .surface {
    display: flex;
    flex-wrap: wrap;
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

  /* Idle: nothing drawn, but the live region stays in the accessibility tree (no hidden or
     display: none, which would make the first message an insertion again). */
  .surface.idle {
    padding: 0;
    background: transparent;
    box-shadow: none;
    pointer-events: none;
  }

  /* A message without room beside the buttons takes the whole line and the buttons go under it,
     instead of being squeezed to a letter a line on a phone or at 200% text. */
  .message {
    flex: 1 1 12rem;
    min-width: 0;
  }

  .actions {
    display: flex;
    gap: var(--space-3);
    margin-inline-start: auto;
  }
</style>
