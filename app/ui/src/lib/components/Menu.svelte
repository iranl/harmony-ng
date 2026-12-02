<script lang="ts">
  import type { Snippet } from 'svelte';
  import Button from './Button.svelte';

  export interface MenuItem {
    id: string;
    label: string;
    disabled?: boolean;
  }

  interface Props {
    /** Accessible name of the trigger button and of the menu. */
    label: string;
    items: MenuItem[];
    /** Called with the id of the picked item. */
    onselect: (id: string) => void;
    /** Content of the trigger button; falls back to the label. */
    trigger?: Snippet;
  }

  let { label, items, onselect, trigger }: Props = $props();

  const menuId = $props.id();
  let root = $state<HTMLDivElement>();
  let triggerElement = $state<HTMLButtonElement>();
  let menu = $state<HTMLUListElement>();
  let open = $state(false);
  let placement = $state<'below' | 'above'>('below');

  // Which item to focus once the menu has opened: ArrowUp enters at the end.
  let pendingFocus: 'first' | 'last' = 'first';

  const MENU_GAP = 4;

  $effect(() => {
    if (!open || !menu) return;
    focusItem(pendingFocus);
    pendingFocus = 'first';
  });

  $effect(() => {
    if (!open || !menu || !triggerElement) return;

    const triggerRect = triggerElement.getBoundingClientRect();
    const menuHeight = menu.getBoundingClientRect().height;
    const spaceBelow = window.innerHeight - triggerRect.bottom;
    placement = spaceBelow < menuHeight + MENU_GAP ? 'above' : 'below';
  });

  $effect(() => {
    if (!open) return;

    function onPointerDown(event: PointerEvent): void {
      if (root && event.target instanceof Node && !root.contains(event.target)) {
        close(false);
      }
    }

    document.addEventListener('pointerdown', onPointerDown);
    return () => document.removeEventListener('pointerdown', onPointerDown);
  });

  function enabledItems(): HTMLButtonElement[] {
    return Array.from(
      menu?.querySelectorAll<HTMLButtonElement>('[role="menuitem"]:not(:disabled)') ?? [],
    );
  }

  function focusItem(which: 'first' | 'last'): void {
    const items = enabledItems();
    const target = which === 'last' ? items[items.length - 1] : items[0];
    target?.focus();
  }

  function close(returnFocus: boolean): void {
    open = false;
    if (returnFocus) triggerElement?.focus();
  }

  function toggle(): void {
    if (open) {
      open = false;
      return;
    }
    pendingFocus = 'first';
    open = true;
  }

  function onTriggerKeydown(event: KeyboardEvent): void {
    if (event.key !== 'ArrowDown' && event.key !== 'ArrowUp') return;

    event.preventDefault();
    const which = event.key === 'ArrowUp' ? 'last' : 'first';
    if (open) {
      focusItem(which);
      return;
    }
    pendingFocus = which;
    open = true;
  }

  function pick(item: MenuItem): void {
    if (item.disabled) return;
    onselect(item.id);
    close(true);
  }

  function onMenuKeydown(event: KeyboardEvent): void {
    const buttons = Array.from(
      menu?.querySelectorAll<HTMLButtonElement>('[role="menuitem"]') ?? [],
    );
    const enabled = buttons.filter((button) => !button.disabled);
    if (enabled.length === 0) return;
    const current = enabled.indexOf(document.activeElement as HTMLButtonElement);

    switch (event.key) {
      case 'ArrowDown': {
        event.preventDefault();
        if (current === -1) enabled[0]?.focus();
        else enabled[(current + 1) % enabled.length]?.focus();
        return;
      }
      case 'ArrowUp': {
        event.preventDefault();
        if (current <= 0) enabled[enabled.length - 1]?.focus();
        else enabled[current - 1]?.focus();
        return;
      }
      case 'Home':
        event.preventDefault();
        enabled[0]?.focus();
        return;
      case 'End':
        event.preventDefault();
        enabled[enabled.length - 1]?.focus();
        return;
      case 'Escape':
        event.preventDefault();
        event.stopPropagation();
        close(true);
        return;
      case 'Tab':
        // Let the browser move on first, then remove the menu under the old focus.
        setTimeout(() => close(false), 0);
        return;
      default:
        return;
    }
  }
</script>

<div class="menu-root" bind:this={root}>
  <Button
    variant="text"
    bind:element={triggerElement}
    aria-haspopup="menu"
    aria-expanded={open}
    aria-controls={open ? menuId : undefined}
    aria-label={label}
    onclick={toggle}
    onkeydown={onTriggerKeydown}
  >
    {#if trigger}{@render trigger()}{:else}{label}{/if}
  </Button>

  {#if open}
    <ul
      id={menuId}
      class="menu"
      data-placement={placement}
      role="menu"
      aria-label={label}
      bind:this={menu}
      onkeydown={onMenuKeydown}
    >
      {#each items as item (item.id)}
        <li role="none">
          <button
            type="button"
            role="menuitem"
            class="item"
            disabled={item.disabled}
            onclick={() => pick(item)}
          >
            {item.label}
          </button>
        </li>
      {/each}
    </ul>
  {/if}
</div>

<style>
  .menu-root {
    position: relative;
    display: inline-block;
  }

  .menu {
    position: absolute;
    z-index: 30;
    top: calc(100% + var(--space-1));
    right: 0;
    overflow-y: auto;
    max-height: calc(100vh - var(--touch-min) - var(--space-2));
    min-width: 180px;
    margin: 0;
    padding: var(--space-1);
    list-style: none;
    background: var(--card);
    border-radius: var(--radius-key);
    box-shadow: var(--shadow-overlay);
    animation: menu-in var(--dur-medium) var(--ease-standard);
  }

  .menu[data-placement='above'] {
    top: auto;
    bottom: calc(100% + var(--space-1));
  }

  .item {
    display: flex;
    align-items: center;
    width: 100%;
    min-height: var(--touch-min);
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-chip);
    background: transparent;
    color: var(--text);
    font-family: var(--font-sans);
    font-size: var(--size-body);
    text-align: start;
    cursor: pointer;
  }

  .item:hover:not(:disabled) {
    background: var(--key);
  }

  .item:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .item:disabled {
    opacity: 0.35;
    cursor: default;
  }

  @keyframes menu-in {
    from {
      opacity: 0;
      transform: translateY(calc(-1 * var(--space-1))) scale(0.98);
    }
    to {
      opacity: 1;
      transform: translateY(0) scale(1);
    }
  }
</style>
