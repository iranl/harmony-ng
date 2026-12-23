<script lang="ts">
  import type { Snippet } from 'svelte';
  import type { HTMLAttributes, HTMLButtonAttributes } from 'svelte/elements';

  export type ButtonVariant = 'filled' | 'tonal' | 'outlined' | 'text' | 'power' | 'inverse';
  export type ButtonSize = 'small' | 'medium' | 'large';

  interface Props extends Omit<HTMLButtonAttributes, 'type' | 'disabled' | 'class'> {
    variant?: ButtonVariant;
    size?: ButtonSize;
    type?: 'button' | 'submit' | 'reset';
    disabled?: boolean;
    loading?: boolean;
    children: Snippet;
    class?: string;
    /** The underlying button, for callers that need its DOM node. */
    element?: HTMLButtonElement;
    onclick?: (event: MouseEvent) => void;
    /** Draws the button as a link to this address, for an action that opens another screen. */
    href?: string;
    /**
     * The id of the text saying what the button acts on (its row's title), read after a label that
     * several buttons of the page share: "Forget HomeNet".
     */
    context?: string;
  }

  let {
    variant = 'filled',
    size = 'medium',
    type = 'button',
    disabled = false,
    loading = false,
    children,
    class: className = '',
    element = $bindable(),
    onclick,
    href,
    context,
    ...rest
  }: Props = $props();

  const labelId = $props.id();
  const labelledby = $derived(context ? `${labelId} ${context}` : undefined);

  // A link takes the attributes every element has (aria-*, data-*, id, title); the button-only
  // ones (form, name, value) mean nothing on it.
  const linkAttributes = $derived(rest as HTMLAttributes<HTMLElement>);

  function handleClick(event: MouseEvent): void {
    if (disabled || loading) {
      event.preventDefault();
      return;
    }

    onclick?.(event);
  }
</script>

{#if href}
  <!-- A link opens its screen: it has no disabled or loading state. -->
  <a
    aria-labelledby={labelledby}
    {...linkAttributes}
    {href}
    class="button {className}"
    data-variant={variant}
    data-size={size}
    {onclick}
  >
    <span class="label" id={context && labelId}>{@render children()}</span>
  </a>
{:else}
  <button
    aria-labelledby={labelledby}
    {...rest}
    bind:this={element}
    {type}
    class="button {className}"
    data-variant={variant}
    data-size={size}
    {disabled}
    aria-disabled={loading ? 'true' : rest['aria-disabled']}
    aria-busy={loading || undefined}
    onclick={handleClick}
  >
    {#if loading}
      <span class="spinner" aria-hidden="true"></span>
    {/if}
    <span class="label" id={context && labelId}>{@render children()}</span>
  </button>
{/if}

<style>
  .button {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: var(--space-2);
    min-height: var(--touch-min);
    margin: 0;
    padding: 0 var(--space-5);
    border: 1px solid transparent;
    border-radius: var(--radius-full);
    font-family: var(--font-sans);
    font-size: var(--size-body);
    font-weight: 500;
    line-height: 1;
    text-align: center;
    text-decoration: none;
    cursor: pointer;
    transition:
      background-color var(--dur-short) var(--ease-standard),
      border-color var(--dur-short) var(--ease-standard),
      color var(--dur-short) var(--ease-standard),
      opacity var(--dur-short) var(--ease-standard);
  }

  .button[data-size='small'] {
    position: relative;
    min-height: 40px;
    padding: 0 var(--space-4);
    font-size: var(--size-label);
  }

  /* The small button keeps its 40 px look; this transparent layer makes the hit area 48 px. */
  .button[data-size='small']::before {
    content: '';
    position: absolute;
    /* From the padding box (the border is not part of 100%), so the layer is 48 px high. */
    inset: min(0px, calc((100% - var(--touch-min)) / 2));
  }

  .button[data-size='large'] {
    min-height: 52px;
    padding: 0 var(--space-6);
    font-size: var(--size-row);
  }

  .button[data-variant='filled'] {
    background: var(--primary);
    color: var(--on-primary);
  }

  .button[data-variant='tonal'] {
    background: var(--primary-container);
    color: var(--on-primary-container);
  }

  .button[data-variant='outlined'] {
    background: transparent;
    border-color: var(--outline);
    color: var(--text);
  }

  .button[data-variant='text'] {
    background: transparent;
    color: var(--primary);
  }

  .button[data-variant='power'] {
    background: var(--power-container);
    color: var(--on-power-container);
  }

  .button[data-variant='inverse'] {
    background: transparent;
    color: var(--on-inverse);
    text-decoration: underline;
  }

  .button:disabled,
  .button[aria-disabled='true'] {
    opacity: 0.38;
    cursor: not-allowed;
  }

  @media (hover: hover) {
    .button[data-variant='filled']:not(:disabled):not([aria-disabled='true']):hover {
      background: var(--primary-container);
      color: var(--on-primary-container);
    }

    .button[data-variant='tonal']:not(:disabled):not([aria-disabled='true']):hover,
    .button[data-variant='outlined']:not(:disabled):not([aria-disabled='true']):hover,
    .button[data-variant='text']:not(:disabled):not([aria-disabled='true']):hover {
      background: var(--key-raised);
    }

    .button[data-variant='power']:not(:disabled):not([aria-disabled='true']):hover {
      background: var(--error);
      color: var(--on-inverse);
    }

    .button[data-variant='inverse']:not(:disabled):not([aria-disabled='true']):hover {
      background: color-mix(in srgb, var(--on-inverse) 12%, transparent);
    }
  }

  .label {
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
  }

  .spinner {
    width: 16px;
    height: 16px;
    border: 2px solid currentColor;
    border-top-color: transparent;
    border-radius: var(--radius-full);
    animation: spin 700ms linear infinite;
  }

  @keyframes spin {
    to {
      transform: rotate(360deg);
    }
  }
</style>
