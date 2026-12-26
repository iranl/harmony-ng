<script lang="ts">
  import type { Snippet } from 'svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import type { KeySnippet } from './Dpad.svelte';
  import KeySlots from './KeySlots.svelte';
  import { ROW, type Slot } from './web-edit';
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
    <KeySlots {section} {keys} columns={ROW} {key} {empty} />
  </section>
{/each}

<style>
  h2 {
    display: flex;
    margin: 0;
    font: inherit;
  }
</style>
