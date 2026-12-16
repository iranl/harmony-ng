<script module lang="ts">
  import type { Snippet } from 'svelte';

  export interface TopBarAction {
    readonly id: string;
    readonly label: string;
    readonly icon: Snippet;
    readonly onclick: () => void;
    readonly disabled?: boolean;
  }
</script>

<script lang="ts">
  import IconButton from './IconButton.svelte';

  let {
    title,
    backLabel,
    onback,
    backDisabled = false,
    actions = [],
    menu,
  }: {
    title: string;
    backLabel: string;
    onback: () => void;
    /** Back waits, as while the screen saves its changes. */
    backDisabled?: boolean;
    actions?: readonly TopBarAction[];
    menu?: Snippet;
  } = $props();
</script>

<header class="top-bar">
  <IconButton
    variant="ghost"
    aria-label={backLabel}
    icon={backIcon}
    disabled={backDisabled}
    onclick={onback}
  />

  <h1 class="top-bar__title" tabindex="-1">{title}</h1>

  <div class="top-bar__trailing">
    {#each actions as action (action.id)}
      <IconButton
        variant="ghost"
        aria-label={action.label}
        icon={action.icon}
        disabled={action.disabled}
        onclick={action.onclick}
      />
    {/each}
    {#if menu}{@render menu()}{/if}
  </div>
</header>

{#snippet backIcon()}
  <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">
    <path
      d="M15 5 8 12l7 7"
      fill="none"
      stroke="currentColor"
      stroke-width="2"
      stroke-linecap="round"
      stroke-linejoin="round"
    />
  </svg>
{/snippet}

<style>
  .top-bar {
    position: sticky;
    top: 0;
    z-index: 2;
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: var(--touch-min);
    padding: calc(var(--space-2) + env(safe-area-inset-top, 0px)) var(--gutter) var(--space-2);
    background: var(--nav);
    border-bottom: 1px solid var(--divider);
  }

  .top-bar__title {
    flex: 1 1 auto;
    min-width: 0;
    margin: 0;
    color: var(--text);
    font-family: var(--font-sans);
    font-size: var(--size-sheet-title);
    font-weight: 500;
    line-height: 1.25;
    /* A long title or a large text size wraps: the screen's name is never cut. */
  }

  .top-bar__title:focus {
    outline: none;
  }

  .top-bar__trailing {
    display: flex;
    flex: 0 0 auto;
    align-items: center;
    gap: var(--space-1);
  }
</style>
