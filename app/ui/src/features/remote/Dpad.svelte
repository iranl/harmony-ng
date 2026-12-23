<script lang="ts" module>
  /** How a remote draws one of its keys. */
  export type KeySnippet = Snippet<[key: RemoteKey, shape: KeyShape | undefined, place: Place]>;
</script>

<script lang="ts">
  import type { Snippet } from 'svelte';
  import type { KeyShape } from './KeyFace.svelte';
  import type { RemoteKey } from './keys';
  import type { Place } from './web-edit';
  import type { BlockKey } from './web-layout';

  /** The arrows around OK (docs/UI_DESIGN.md 7.3). */
  interface Props {
    block: Record<BlockKey, RemoteKey>;
    key: KeySnippet;
  }

  let { block, key }: Props = $props();
</script>

<div class="dpad">
  {#each ['up', 'left', 'select', 'right', 'down'] as const as role (role)}
    <div class={role}>
      {@render key(block[role], role === 'select' ? 'round' : 'segment', { kind: 'key', role })}
    </div>
  {/each}
</div>

<style>
  /* The ring: four segments around OK, on one round key surface. */
  .dpad {
    display: grid;
    /* minmax(0, …): a caption in a segment wraps in it and leaves the ring round. */
    grid-template:
      '. up .' minmax(0, 1fr)
      'left select right' minmax(0, 1.3fr)
      '. down .' minmax(0, 1fr)
      / minmax(0, 1fr) minmax(0, 1.3fr) minmax(0, 1fr);
    align-self: center;
    /*
     * The ring takes what the height leaves: a phone shows the whole keypad without scrolling.
     * --dpad-less: the height something above the keypad takes (ActivityStates).
     */
    width: min(100%, 18rem, 34svh - var(--dpad-less, 0px));
    min-width: min(12rem, 100%);
    aspect-ratio: 1;
    overflow: hidden;
    border-radius: var(--radius-full);
    background: var(--key);
  }

  .dpad > div {
    display: flex;
  }

  .dpad > div > :global(.remote-key) {
    flex: 1;
  }

  .up {
    grid-area: up;
  }

  .down {
    grid-area: down;
  }

  .left {
    grid-area: left;
  }

  .right {
    grid-area: right;
  }

  .select {
    grid-area: select;
  }

  .select > :global(.remote-key) {
    background: var(--key-raised);
    font-size: var(--size-row);
  }

  :global([data-theme='signature-glass']) .dpad {
    background: var(--glass-pad);
  }
  :global([data-theme='signature-glass']) .select > :global(.remote-key:enabled) {
    position: relative;
    isolation: isolate;
  }

  /* Fade the gradient over the raised key. Pointer capture can clear :active during a hold. */
  :global([data-theme='signature-glass']) .select > :global(.remote-key:enabled)::before {
    content: '';
    position: absolute;
    inset: 0;
    z-index: -1;
    border-radius: inherit;
    background: var(--glass-ok);
    opacity: var(--ok-highlight, 0);
    transition: opacity var(--dur-short) var(--ease-standard);
  }

  :global([data-theme='signature-glass'])
    .select
    > :global(.remote-key:enabled:not(.pressed):not(:active)) {
    --ok-highlight: 1;
    color: var(--on-primary);
  }
</style>
