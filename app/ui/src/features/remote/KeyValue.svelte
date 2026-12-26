<script lang="ts">
  import { boundText, boundValue, type FixedValue, type HaValueSpec } from '../devices/ha-value';
  import HaValueField from '../devices/HaValueField.svelte';

  /**
   * The fixed value or step of a key's Home Assistant command, stored as it is typed. The text
   * stays the one typed, also when nothing can be stored for it, until the remote changes in
   * another way: an undo, another command.
   */
  interface Props {
    spec: HaValueSpec | null;
    /** The key, with its stored value or step. */
    stored: { value?: unknown; by?: unknown };
    /** Another one after each change of the remote. */
    revision: unknown;
    onvalue: (fixed: FixedValue) => void;
  }

  let { spec, stored, revision, onvalue }: Props = $props();

  let typed = $state.raw<{ text: string | number; revision: unknown } | null>(null);
  const text = $derived(typed?.revision === revision ? typed!.text : boundText(spec, stored));

  function type(text: string | number): void {
    onvalue(boundValue(spec, stored, text));
    typed = { text, revision };
  }
</script>

<HaValueField {spec} {stored} bind:value={() => text, type} />
