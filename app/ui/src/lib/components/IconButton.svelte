<script lang="ts">
  import type { Snippet } from 'svelte';
  import type { HTMLButtonAttributes } from 'svelte/elements';

  interface Props extends Omit<HTMLButtonAttributes, 'type' | 'disabled' | 'aria-label' | 'class'> {
    'aria-label': string;
    icon: Snippet;
    /** A ghost button sits on a bar or a card; a solid one stands on its own. */
    variant?: 'solid' | 'ghost';
    /** A small button draws 40 px and keeps the 48 px hit area, for rows of actions. */
    size?: 'default' | 'small';
    type?: 'button' | 'submit' | 'reset';
    disabled?: boolean;
    class?: string;
    /** The underlying button, for callers that need its DOM node. */
    element?: HTMLButtonElement;
    /** Draws the button as a link to this address, for an action that opens another screen. */
    href?: string;
    onclick?: (event: MouseEvent) => void;
  }

  let {
    'aria-label': ariaLabel,
    icon,
    variant = 'solid',
    size = 'default',
    type = 'button',
    disabled = false,
    class: className = '',
    element = $bindable(),
    href,
    onclick,
    ...rest
  }: Props = $props();
</script>

<!-- A link opens its screen: it has no type and no disabled state. -->
<svelte:element
  this={href ? 'a' : 'button'}
  {...rest}
  bind:this={() => element, (node) => (element = node as HTMLButtonElement)}
  {href}
  type={href ? undefined : type}
  class="icon-button {className}"
  data-variant={variant}
  data-size={size}
  disabled={href ? undefined : disabled}
  aria-label={ariaLabel}
  {onclick}
>
  <span class="icon" aria-hidden="true">{@render icon()}</span>
</svelte:element>

<style>
  .icon-button {
    display: inline-grid;
    place-items: center;
    width: var(--touch-min);
    height: var(--touch-min);
    margin: 0;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    color: var(--text);
    cursor: pointer;
    transition:
      background-color var(--dur-short) var(--ease-standard),
      opacity var(--dur-short) var(--ease-standard);
  }

  /* The margin and the transparent layer over it make the 48 px, so two of them never overlap. */
  .icon-button[data-size='small'] {
    position: relative;
    width: 40px;
    height: 40px;
    margin: calc((var(--touch-min) - 40px) / 2);
  }

  .icon-button[data-size='small']::before {
    content: '';
    position: absolute;
    inset: calc((40px - var(--touch-min)) / 2);
  }

  .icon-button[data-variant='solid'] {
    background: var(--key);
  }

  .icon-button[data-variant='ghost'] {
    background: transparent;
  }

  .icon {
    display: inline-grid;
    place-items: center;
    width: 24px;
    height: 24px;
  }

  .icon :global(svg) {
    width: 100%;
    height: 100%;
  }

  @media (hover: hover) {
    .icon-button[data-variant='solid']:not(:disabled):hover {
      background: var(--key-raised);
    }

    .icon-button[data-variant='ghost']:not(:disabled):hover {
      background: var(--key);
    }
  }

  .icon-button:disabled {
    opacity: 0.38;
    cursor: not-allowed;
  }
</style>
