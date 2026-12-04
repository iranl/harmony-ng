<script lang="ts">
  import type { Snippet } from 'svelte';
  import type { HTMLButtonAttributes } from 'svelte/elements';

  interface Props extends Omit<HTMLButtonAttributes, 'type' | 'disabled' | 'aria-label' | 'class'> {
    'aria-label': string;
    icon: Snippet;
    /** A ghost button sits on a bar or a card; a solid one stands on its own. */
    variant?: 'solid' | 'ghost';
    type?: 'button' | 'submit' | 'reset';
    disabled?: boolean;
    class?: string;
    /** The underlying button, for callers that need its DOM node. */
    element?: HTMLButtonElement;
    onclick?: (event: MouseEvent) => void;
  }

  let {
    'aria-label': ariaLabel,
    icon,
    variant = 'solid',
    type = 'button',
    disabled = false,
    class: className = '',
    element = $bindable(),
    onclick,
    ...rest
  }: Props = $props();
</script>

<button
  {...rest}
  bind:this={element}
  {type}
  class="icon-button {className}"
  data-variant={variant}
  {disabled}
  aria-label={ariaLabel}
  {onclick}
>
  <span class="icon" aria-hidden="true">{@render icon()}</span>
</button>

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
