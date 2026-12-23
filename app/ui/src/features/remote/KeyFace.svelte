<script lang="ts" module>
  /** `key` a keypad key, `round` OK, `segment` a part of the D-pad ring. */
  export type KeyShape = 'key' | 'round' | 'segment';
</script>

<script lang="ts">
  import type { Snippet } from 'svelte';
  import type { HTMLButtonAttributes } from 'svelte/elements';
  import Icon from '../../lib/components/Icon.svelte';
  import { keyIcon } from './key-icons';
  import { KEY_COLOURS, type RemoteKey } from './keys';

  /**
   * How a key of the remote looks (docs/UI_DESIGN.md 8): its icon or its caption, on the key's
   * surface in its colour. What a press does is its user's: RemoteKey sends, the editor selects.
   */
  interface Props extends Omit<HTMLButtonAttributes, 'type' | 'class'> {
    key: Pick<RemoteKey, 'role' | 'label' | 'captioned' | 'tint'>;
    shape?: KeyShape;
    pressed?: boolean;
    /** A key that is held keeps the finger: the page does not scroll from it. */
    held?: boolean;
    /** Sends nothing now, but can still be pressed: in the editor. */
    unbound?: boolean;
    element?: HTMLButtonElement;
    /** The key's face; its icon or its caption when left out. */
    children?: Snippet;
  }

  let {
    key,
    shape = 'key',
    pressed = false,
    held = false,
    unbound = false,
    element = $bindable(),
    children,
    ...rest
  }: Props = $props();

  const icon = $derived(keyIcon(key));
</script>

<button
  {...rest}
  bind:this={element}
  type="button"
  class="remote-key"
  class:pressed
  class:held
  class:unbound
  data-shape={shape}
  data-colour={KEY_COLOURS.find((colour) => colour === key.role)}
  data-tint={key.tint}
  oncontextmenu={(event) => event.preventDefault()}
>
  {#if children}{@render children()}{:else if icon}<Icon paths={icon} />{:else}<span
      class="caption"
    >
      {key.label}
    </span>{/if}
</button>

<style>
  .remote-key {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    min-width: var(--key-min);
    min-height: var(--key-min);
    padding: var(--space-1) var(--space-2);
    border: 0;
    border-radius: var(--radius-key);
    background: var(--key);
    color: var(--text);
    font: inherit;
    font-size: var(--size-caption);
    font-weight: 500;
    line-height: 1.2;
    cursor: pointer;
    /* A key that fires once lets the page scroll from it; a held one keeps the finger. */
    touch-action: manipulation;
    user-select: none;
    -webkit-user-select: none;
    -webkit-touch-callout: none;
    transition: background-color var(--dur-short) var(--ease-standard);
  }

  .remote-key.held {
    touch-action: none;
  }

  .remote-key:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  /* Selected in the editor. */
  .remote-key[aria-pressed='true'] {
    outline: 2px solid var(--primary);
    outline-offset: 1px;
  }

  .remote-key:hover:not(:disabled),
  .remote-key.pressed {
    background: var(--key-raised);
  }

  /* A saved button's colour tints the key: the label keeps its contrast in every theme. */
  .remote-key[data-tint] {
    background: color-mix(in srgb, var(--tint) 28%, var(--key));
  }

  .remote-key[data-tint]:hover:not(:disabled),
  .remote-key[data-tint].pressed {
    background: color-mix(in srgb, var(--tint) 28%, var(--key-raised));
  }

  .remote-key[data-tint='red'] {
    --tint: var(--key-red);
  }

  .remote-key[data-tint='green'] {
    --tint: var(--key-green);
  }

  .remote-key[data-tint='yellow'] {
    --tint: var(--key-yellow);
  }

  .remote-key[data-tint='blue'] {
    --tint: var(--key-blue);
  }

  .remote-key:disabled {
    opacity: 0.35;
    cursor: default;
  }

  .remote-key.unbound {
    background: none;
    color: var(--text-variant);
    text-decoration: line-through;
  }

  .remote-key[data-shape='round'] {
    border-radius: var(--radius-full);
  }

  .remote-key[data-shape='segment'] {
    min-width: 0;
    min-height: 0;
    border-radius: 0;
    background: transparent;
  }

  .remote-key[data-shape='segment']:hover:not(:disabled),
  .remote-key[data-shape='segment'].pressed {
    background: var(--key-raised);
  }

  /* The colour keys carry a bar of their colour; the caption says which colour it is. */
  .remote-key[data-colour] {
    flex-direction: column;
    gap: var(--space-1);
  }

  .remote-key[data-colour]::before {
    content: '';
    width: 24px;
    height: 6px;
    border-radius: var(--radius-full);
  }

  .remote-key[data-colour='red']::before {
    background: var(--key-red);
  }

  .remote-key[data-colour='green']::before {
    background: var(--key-green);
  }

  .remote-key[data-colour='yellow']::before {
    background: var(--key-yellow);
  }

  .remote-key[data-colour='blue']::before {
    background: var(--key-blue);
  }

  /* A long caption ("Enregistrements") breaks between syllables, with a hyphen, not anywhere. */
  .caption {
    overflow-wrap: break-word;
    hyphens: auto;
    text-align: center;
  }

  @media (prefers-reduced-motion: reduce) {
    .remote-key {
      transition: none;
    }
  }
</style>
