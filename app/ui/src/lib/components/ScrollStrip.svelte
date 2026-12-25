<script lang="ts">
  import leftIcon from '@phosphor-icons/core/assets/regular/caret-left.svg?raw';
  import rightIcon from '@phosphor-icons/core/assets/regular/caret-right.svg?raw';
  import type { Snippet } from 'svelte';
  import { phosphorPaths } from '../icons/phosphor';
  import Icon from './Icon.svelte';

  /**
   * One row that scrolls sideways, faded on the side where there is more. A finger, a trackpad and
   * the keyboard scroll it by themselves; a mouse gets an arrow on that side.
   */
  interface Props {
    children: Snippet;
    /** Names the strip and makes it a stop for the keyboard while it scrolls: it holds no control. */
    label?: string;
    /** Only a compact window (docs/UI_DESIGN.md 6.1) has the row: the content wraps on others. */
    wraps?: boolean;
    /** Each time it changes, the pressed button of the row comes in view. */
    current?: string | null;
  }

  let { children, label, wraps = false, current }: Props = $props();

  let strip = $state<HTMLElement>();
  let room = $state(0);
  let needed = $state(0);
  let scrolled = $state(0);
  const before = $derived(scrolled > 1);
  const more = $derived(scrolled < needed - room - 1);

  function center(item: Element | null | undefined): void {
    if (!strip || !item) return;
    const [outer, inner] = [strip.getBoundingClientRect(), item.getBoundingClientRect()];
    strip.scrollLeft += inner.x + inner.width / 2 - (outer.x + outer.width / 2);
  }

  $effect(() => {
    void [current, room, needed];
    center(strip?.querySelector('[aria-pressed="true"]'));
  });

  // What the keyboard reaches stops clear of the fade. Not a press, whose button must not move.
  function focusin({ target, currentTarget }: FocusEvent): void {
    if (target !== currentTarget && target instanceof Element && target.matches(':focus-visible'))
      center(target);
  }
</script>

<div class="scroller">
  <!-- svelte-ignore a11y_no_noninteractive_tabindex -->
  <div
    class="strip"
    class:before
    class:more
    role={label ? 'group' : undefined}
    aria-label={label}
    tabindex={label && needed > room ? 0 : undefined}
    bind:this={strip}
    bind:clientWidth={room}
    onfocusin={focusin}
    onscroll={({ currentTarget }) => (scrolled = currentTarget.scrollLeft)}
  >
    <div class="content" class:wraps bind:offsetWidth={needed}>{@render children()}</div>
  </div>
  {#if before}{@render arrow('start', -1, leftIcon)}{/if}
  {#if more}{@render arrow('end', 1, rightIcon)}{/if}
</div>

{#snippet arrow(side: string, direction: 1 | -1, icon: string)}
  <!-- For the mouse alone: the keyboard and screen readers go from button to button, and the focus
       stays where it is. -->
  <button
    type="button"
    class="arrow {side}"
    tabindex="-1"
    aria-hidden="true"
    onmousedown={(event) => event.preventDefault()}
    onclick={() => strip?.scrollBy({ left: direction * room * 0.75 })}
  >
    <Icon paths={phosphorPaths(icon)} size={20} />
  </button>
{/snippet}

<style>
  .scroller {
    position: relative;
    min-width: 0;
  }

  .strip {
    --arrow-start: 0px;
    --arrow-end: 0px;
    --fade-start: 0px;
    --fade-end: 0px;
    overflow-x: auto;
    scrollbar-width: none;
    border-radius: var(--radius-chip);
  }

  /* Only the arrow's own scroll glides: a gliding row would lose its place to the next focus. */
  .scroller:has(.arrow:hover) .strip {
    scroll-behavior: smooth;
  }

  .strip.before {
    --fade-start: var(--space-7);
  }

  .strip.more {
    --fade-end: var(--space-7);
  }

  /* In place of a scrollbar: the row goes on that way. The mask would cut the focus ring off. */
  .strip:is(.before, .more):not(:focus-visible) {
    mask-image: linear-gradient(
      to right,
      transparent var(--arrow-start),
      #000 var(--fade-start),
      #000 calc(100% - var(--fade-end)),
      transparent calc(100% - var(--arrow-end))
    );
  }

  .strip:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .content {
    width: max-content;
    min-width: 100%;
  }

  .arrow {
    display: none;
    position: absolute;
    top: 0;
    bottom: 0;
    place-items: center;
    width: var(--space-5);
    padding: 0;
    border: 0;
    background: none;
    color: var(--text);
    cursor: pointer;
  }

  .start {
    left: 0;
  }

  .end {
    right: 0;
  }

  @media (hover: hover) {
    .arrow {
      display: grid;
    }

    /* The buttons fade out before the arrow, not under it. */
    .strip.before {
      --arrow-start: var(--space-5);
    }

    .strip.more {
      --arrow-end: var(--space-5);
    }
  }

  @media (min-width: 600px) and (min-height: 480px) {
    .wraps {
      width: auto;
    }
  }
</style>
