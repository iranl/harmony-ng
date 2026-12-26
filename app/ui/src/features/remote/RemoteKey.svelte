<script lang="ts">
  import type { Snippet } from 'svelte';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import KeyFace, { type KeyShape } from './KeyFace.svelte';
  import { KeyPress } from './key-press';
  import { keyTarget, type RemoteKey } from './keys';

  /**
   * One key of the remote (docs/UI_DESIGN.md 8, 10.1): a button named by its caption, which sends
   * its command when pressed as {@link KeyPress} says. A key with no command shows, inactive.
   */
  interface Props {
    key: RemoteKey;
    sender: Pick<CommandSender, 'send'>;
    shape?: KeyShape;
    /** What the key sends, for the status line while a mouse is over it; null when it leaves. */
    onpreview?: (text: string | null) => void;
    /** The key's face; its icon or its caption when left out. */
    children?: Snippet;
  }

  let { key, sender, shape = 'key', onpreview, children }: Props = $props();

  let element = $state<HTMLButtonElement>();
  let pressed = $state(false);

  const press = $derived(
    new KeyPress(async (action) => {
      if (key.binding) {
        const { device, command, value, by } = key.binding;
        await sender.send(device, command, { action, label: key.label, value, by });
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
      const { device, command, value, by } = key.binding;
      void sender.send(device, command, { label: key.label, value, by });
    }
  }
</script>

<svelte:window onblur={cancel} onpagehide={closing} />
<svelte:document onvisibilitychange={hidden} />

<KeyFace
  bind:element
  {key}
  {shape}
  {pressed}
  held={key.repeats}
  aria-label={key.label}
  disabled={key.binding === null}
  onpointerdown={down}
  onpointerup={up}
  onpointermove={move}
  onpointerleave={leave}
  onpointercancel={cancel}
  onpointerenter={enter}
  onclick={click}
  {children}
/>
