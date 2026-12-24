<script lang="ts">
  import { formValue, valueText, type HaValueSpec } from '../devices/ha-value';
  import HaValueField from '../devices/HaValueField.svelte';

  /**
   * The fixed value of a key's Home Assistant command, stored as it is typed. The text stays the
   * one typed, also when nothing can be stored for it, until the remote changes in another way:
   * an undo, another command.
   */
  interface Props {
    spec: HaValueSpec | null;
    /** The stored value. */
    value: unknown;
    /** Another one after each change of the remote. */
    revision: unknown;
    onvalue: (value: number | string | undefined) => void;
  }

  let { spec, value, revision, onvalue }: Props = $props();

  let typed = $state.raw<{ text: string | number; revision: unknown } | null>(null);
  const text = $derived(typed?.revision === revision ? typed!.text : valueText(spec, value));

  function type(text: string | number): void {
    onvalue(formValue(spec, value, text).value);
    typed = { text, revision };
  }
</script>

<HaValueField {spec} bind:value={() => text, type} />
