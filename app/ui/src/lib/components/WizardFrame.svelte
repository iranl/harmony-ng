<script lang="ts">
  import { untrack, type Snippet } from 'svelte';
  import { keepSnackbarAbove } from './snackbar.svelte.js';
  import WizardSteps, { type WizardStep } from './WizardSteps.svelte';

  /**
   * A wizard's page (docs/UI_DESIGN.md 10.2): its steps, the step's question (26 px asked, 24
   * the nearest type size) and line of help, the step, and a bar at the bottom with its
   * messages and buttons (Back, Next, Save), the app snackbar kept above it.
   */
  interface Props {
    /** Accessible name of the list of steps. */
    label: string;
    /** "Step 2 of 5", in the user's language. */
    counter: string;
    steps: WizardStep[];
    current: number;
    reachable: number;
    /** Reopens a step; left out when none can be any more. */
    onselect?: (index: number) => void;
    question: string;
    help: string;
    /** Standing conditions above the steps (a list that could not be read). */
    top?: Snippet;
    children: Snippet;
    /** The bar's buttons, at its end. */
    actions: Snippet;
    /** The bar's start, away from Next: messages to keep in sight, and Delete. */
    start?: Snippet;
  }

  let {
    label,
    counter,
    steps,
    current,
    reachable,
    onselect,
    question,
    help,
    top,
    children,
    actions,
    start,
  }: Props = $props();

  let title = $state<HTMLElement>();
  let shown = untrack(() => current);

  // Another step changes the whole page under a button that stays, or goes: its question takes the
  // focus, which reads it, as a new screen's heading does.
  $effect(() => {
    if (current === shown) return;
    shown = current;
    title?.focus({ preventScroll: true });
  });
</script>

<div class="wizard">
  {@render top?.()}
  <WizardSteps {label} {counter} {steps} {current} {reachable} {onselect} />

  <header class="question">
    <h2 class="title" tabindex="-1" bind:this={title}>{question}</h2>
    <p class="help">{help}</p>
  </header>

  {@render children()}

  <div class="bar" {@attach keepSnackbarAbove()}>
    {@render start?.()}
    <span class="spacer"></span>
    {@render actions()}
  </div>
</div>

<style>
  .wizard {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }

  .question {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .title {
    margin: 0;
    font-size: var(--size-remote-title);
    font-weight: 500;
    line-height: 1.2;
    color: var(--text);
  }

  .help {
    margin: 0;
    color: var(--text-variant);
  }

  /* Back and Next stay in reach at the bottom of the page. */
  .bar {
    position: sticky;
    /* Above the shell's bottom bar, which a medium window keeps on a sub-page. */
    bottom: var(--shell-bottom-inset, 0px);
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: flex-end;
    gap: var(--space-3);
    padding: var(--space-3) 0;
    border-top: 1px solid var(--divider);
    background: var(--canvas);
  }

  .spacer {
    flex: 1;
  }

  /* Back, Next and Save share a line of a 360 px phone. */
  @media (max-width: 599px) {
    .bar {
      column-gap: var(--space-2);
    }

    .bar :global(.button) {
      padding-inline: var(--space-4);
    }
  }
</style>
