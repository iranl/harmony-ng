<script lang="ts">
  import type { Snippet } from 'svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import RemotePicture, { type KeyState } from './RemotePicture.svelte';
  import type { RemoteDrawing } from './remote-drawings';

  /**
   * A picture of more keys of the slot's map, under the remote: a touch remote's number pad and
   * gesture screen, a Smart Keyboard's typing keys. A pad no wider than the number pad stays
   * small; a wider one takes the width it is given.
   */
  interface Props {
    label: string;
    hint: string;
    /** None: the hint says why there is nothing to bind. */
    drawing: RemoteDrawing | null;
    keys: (id: string) => KeyState;
    selected: string | null;
    onselect: (id: string) => void;
    /** Options shown above the picture. */
    children?: Snippet;
  }

  let { label, hint, drawing, keys, selected, onselect, children }: Props = $props();
</script>

<section class="pad">
  <SectionLabel {label} />
  <p class="hint">{hint}</p>
  {@render children?.()}
  {#if drawing}
    <div class:small={drawing.view[2] <= 320}>
      <RemotePicture {drawing} {label} {keys} {selected} {onselect} />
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
</style>
