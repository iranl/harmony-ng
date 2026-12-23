<script lang="ts">
  import type { Snippet } from 'svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import { keyIcon } from './key-icons';
  import { KeyPress } from './key-press';
  import { KEY_COLOURS, keyTarget, type RemoteKey } from './keys';

  /**
   * One key of the remote (docs/UI_DESIGN.md 8, 10.1): a button named by its caption, which sends
   * its command when pressed as {@link KeyPress} says. A key with no command shows, inactive.
   */
  interface Props {
    key: RemoteKey;
    sender: Pick<CommandSender, 'send'>;
    /** `key` a keypad key, `round` OK, `segment` a part of the D-pad ring. */
    shape?: 'key' | 'round' | 'segment';
    /** What the key sends, for the status line while a mouse is over it; null when it leaves. */
    onpreview?: (text: string | null) => void;
    /** The key's face; its icon or its caption when left out. */
    children?: Snippet;
  }

  let { key, sender, shape = 'key', onpreview, children }: Props = $props();

  let element = $state<HTMLButtonElement>();
  let pressed = $state(false);

  const icon = $derived(keyIcon(key));

  const press = $derived(
    new KeyPress(async (action) => {
      if (key.binding) {
        const { device, command, value } = key.binding;
        await sender.send(device, command, { action, label: key.label, value });
      }
    }, key.repeats),
  );

  // A key that changes or goes away while it is held is let go.
  $effect(() => {
    const current = press;
    return () => current.cancel();
  });

  function down(event: PointerEvent): void {
    if (event.button !== 0) return;
    pressed = true;
    press.press();
  }

  function up(): void {
    if (!pressed) return;
    pressed = false;
    press.release();
  }

  function cancel(): void {
    if (!pressed) return;
    pressed = false;
    press.cancel();
  }

  // A page left for another window, tab or app lets a held key go: its pointerup goes elsewhere.
  // A page closed or hidden sends the release at once (KeyPress.leave).
  function hidden(): void {
    if (document.visibilityState === 'hidden') closing();
  }

  function closing(): void {
    if (!pressed) return;
    pressed = false;
    press.leave();
  }

  // A touch keeps sending its moves to the key it started on: a finger that slides off is seen
  // here, a mouse by `pointerleave`.
  function move(event: PointerEvent): void {
    if (!pressed || !element) return;
    const box = element.getBoundingClientRect();
    const inside =
      event.clientX >= box.left &&
      event.clientX <= box.right &&
      event.clientY >= box.top &&
      event.clientY <= box.bottom;
    if (!inside) cancel();
  }

  function leave(): void {
    cancel();
    onpreview?.(null);
  }

  function enter(event: PointerEvent): void {
    if (event.pointerType === 'mouse') onpreview?.(keyTarget(key));
  }

  // A key pressed from the keyboard or a screen reader clicks without a pointer (detail 0): one
  // tap. A pointer's own click follows its release, which has sent already.
  function click(event: MouseEvent): void {
    if (event.detail === 0 && key.binding) {
      const { device, command, value } = key.binding;
      void sender.send(device, command, { label: key.label, value });
    }
  }
</script>

<svelte:window onblur={cancel} onpagehide={closing} />
<svelte:document onvisibilitychange={hidden} />

<button
  bind:this={element}
  type="button"
  class="remote-key"
  class:pressed
  class:repeats={key.repeats}
  data-shape={shape}
  data-colour={KEY_COLOURS.find((colour) => colour === key.role)}
  data-tint={key.tint}
  aria-label={key.label}
  disabled={key.binding === null}
  onpointerdown={down}
  onpointerup={up}
  onpointermove={move}
  onpointerleave={leave}
  onpointercancel={cancel}
  onpointerenter={enter}
  onclick={click}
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

  .remote-key.repeats {
    touch-action: none;
  }

  .remote-key:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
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
