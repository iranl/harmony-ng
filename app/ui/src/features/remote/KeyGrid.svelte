<script lang="ts">
  import type { Snippet } from 'svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import type { KeySnippet } from './Dpad.svelte';
  import type { Slot } from './web-edit';
  import type { ShownSection } from './web-layout';

  /** The sections of a remote's keys (docs/UI_DESIGN.md 7.3), four slots a row. */
  interface Props {
    sections: readonly ShownSection[];
    key: KeySnippet;
    /** A section's heading; its title, if it has one, when left out. */
    heading?: Snippet<[title: string | null, section: number]>;
    /** An empty slot; nothing when left out. */
    empty?: Snippet<[place: Slot]>;
  }

  let { sections, key, heading, empty }: Props = $props();
  const uid = $props.id();
</script>

{#each sections as { title, keys }, section (section)}
  {@const id = title === null ? undefined : `${uid}-${section}`}
  <section aria-labelledby={id}>
    {#if heading}
      <h2 {id}>{@render heading(title, section)}</h2>
    {:else if title !== null}
      <SectionLabel {id} label={title} />
    {/if}
    <div class="slots">
      {#each keys as shown, slot (slot)}
        {@const place: Slot = { kind: 'slot', section, slot }}
        {#if shown}{@render key(shown, undefined, place)}{:else if empty}{@render empty(
            place,
          )}{:else}<span></span>{/if}
      {/each}
    </div>
  </section>
{/each}

<style>
  h2 {
    display: flex;
    margin: 0;
    font: inherit;
  }

  /* Four on every window, so that an empty slot stays where it was left. */
  .slots {
    display: grid;
    grid-template-columns: repeat(4, minmax(0, 1fr));
    gap: var(--space-2);
  }
</style>
