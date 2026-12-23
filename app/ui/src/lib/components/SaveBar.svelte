<script lang="ts">
  import type { Snippet } from 'svelte';
  import Button from './Button.svelte';
  import { keepSnackbarAbove } from './snackbar.svelte.js';

  /**
   * The Save bar of a settings page (docs/UI_DESIGN.md 10.2): it stays at the bottom of the
   * window, above the bottom bar, is disabled until something changed, and shows the form's first
   * problem above its button. A form that saves in more than one way puts its other buttons
   * before Save, off whenever Save is.
   */
  interface Props {
    label: string;
    /** Something changed since the last save. */
    dirty: boolean;
    saving?: boolean;
    /** The first problem of the form, which keeps it from being saved. */
    problem?: string;
    /** Another action of the form runs: the bar is off, without showing Save as running. */
    locked?: boolean;
    /** The other buttons, given whether they are off. */
    secondary?: Snippet<[off: boolean]>;
    /** The id of the form's title, when the page has several bars (Button's `context`). */
    context?: string;
    onsave: () => void;
  }

  let {
    label,
    dirty,
    saving = false,
    problem,
    locked = false,
    secondary,
    context,
    onsave,
  }: Props = $props();

  const blocked = $derived(!dirty || Boolean(problem) || locked);
</script>

<!-- It sticks to the bottom of the window: a snackbar there would hide its buttons. -->
<div class="save-bar" {@attach keepSnackbarAbove()}>
  <!-- Always there, so that a problem which turns Save off is announced. -->
  <div class="live" aria-live="polite">
    {#if problem && dirty}
      <p class="problem">{problem}</p>
    {/if}
  </div>
  <div class="actions">
    {@render secondary?.(blocked || saving)}
    <Button {context} disabled={blocked} loading={saving} onclick={onsave}>{label}</Button>
  </div>
</div>

<style>
  .save-bar {
    position: sticky;
    /* The shell sets the height of its bottom bar, which also sticks to the bottom. */
    bottom: var(--shell-bottom-inset, 0px);
    z-index: 1;
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: flex-end;
    gap: var(--space-2) var(--space-4);
    margin-top: var(--space-5);
    padding: var(--space-3) 0;
    border-top: 1px solid var(--divider);
    background: var(--canvas);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
  }

  .live {
    flex: 1 1 12rem;
  }

  /* Empty, it takes no room, gap included, but stays in the accessibility tree. */
  .live:empty {
    position: absolute;
  }

  .problem {
    margin: 0;
    color: var(--error);
    font-size: var(--size-label);
    line-height: 1.4;
  }
</style>
