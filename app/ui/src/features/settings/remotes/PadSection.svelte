<script lang="ts">
  import type { Snippet } from 'svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import RemotePicture, { type KeyState } from './RemotePicture.svelte';
  import type { RemoteDrawing } from './remote-drawings';

  /**
   * A picture of more keys of the slot's map, under the remote: a touch remote's number pad and
   * gesture screen, a Smart Keyboard's typing keys. A pad no wider than the number pad stays
   * small; a wider one takes the width it is given and, on a narrow screen, keeps its smallest key
   * 48 px (docs/UI_DESIGN.md section 5): it then scrolls sideways, faded at the edge where more
   * keys are.
   */
  interface Props {
    label: string;
    hint: string;
    /** None: the hint says why there is nothing to bind. */
    drawing: RemoteDrawing | null;
    keys: (id: string) => KeyState;
    selected: string | null;
    onselect: (id: string) => void;
    /** The key held down on the physical remote. */
    pressed?: string | null;
    /** Options shown above the picture. */
    children?: Snippet;
  }

  let {
    label,
    hint,
    drawing,
    keys,
    selected,
    onselect,
    pressed = null,
    children,
  }: Props = $props();

  const TOUCH_TARGET = 48;

  let frame = $state<HTMLDivElement>();
  let frameWidth = $state(0);
  let pictureWidth = $state(0);
  let scrolled = $state(0);

  const small = $derived(drawing !== null && drawing.view[2] <= 320);
  /** The wide picture's width at which its smallest key side is a touch target. */
  const minWidth = $derived.by(() => {
    if (!drawing || small) return 0;
    const sides = drawing.keys.flatMap((key) =>
      key.rect ? [key.rect[2], key.rect[3]] : key.circle ? [key.circle[2] * 2] : [],
    );
    return Math.ceil((drawing.view[2] * TOUCH_TARGET) / Math.min(...sides));
  });

  // Brings the selected key into the frame, when it is one of this picture's.
  $effect(() => {
    if (!frame || !drawing?.keys.some((key) => key.id === selected)) return;
    const key = frame.querySelector(`[data-key="${selected}"]`)!.getBoundingClientRect();
    const box = frame.getBoundingClientRect();
    if (key.left < box.left) frame.scrollLeft -= box.left - key.left + TOUCH_TARGET;
    else if (key.right > box.right) frame.scrollLeft += key.right - box.right + TOUCH_TARGET;
  });
</script>

<section class="pad">
  <SectionLabel {label} />
  <p class="hint">{hint}</p>
  {@render children?.()}
  {#if drawing}
    <div class:small>
      <div
        class="frame"
        class:more-before={scrolled > 1}
        class:more-after={scrolled < pictureWidth - frameWidth - 1}
        style:--min-width="{minWidth}px"
        bind:this={frame}
        bind:clientWidth={frameWidth}
        onscroll={() => (scrolled = frame!.scrollLeft)}
      >
        <div class="picture" bind:clientWidth={pictureWidth}>
          <RemotePicture {drawing} {label} {keys} {selected} {onselect} {pressed} />
        </div>
      </div>
    </div>
  {/if}
</section>

<style>
  .pad {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .small {
    width: 100%;
    max-width: 300px;
    margin-inline: auto;
  }

  .hint {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .frame {
    overflow-x: auto;
    overscroll-behavior-x: contain;
  }

  /* The keys past the edge fade out: the picture goes on that way. */
  .frame.more-after {
    mask-image: linear-gradient(to right, #000 85%, transparent);
  }

  .frame.more-before {
    mask-image: linear-gradient(to left, #000 85%, transparent);
  }

  .frame.more-before.more-after {
    mask-image: linear-gradient(to right, transparent, #000 15%, #000 85%, transparent);
  }

  /* The wide layout of the page has room for the whole picture. */
  @media (max-width: 899px) {
    .picture {
      min-width: var(--min-width);
    }
  }
</style>
