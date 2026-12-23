<script lang="ts">
  import Chip from '../../lib/components/Chip.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { BT_MODIFIERS, MODIFIER_LABELS, type BtModifier } from '../remote/bt-keys';
  import { chordLabel, parseChord, withChord } from './bt-chord';

  /**
   * Ctrl, Shift, Alt and Win for the code of a Bluetooth command: each a toggle that rewrites the
   * code (`ctrl+shift+t`), with the chord it sends. Offered for a keyboard key only: a consumer
   * (media) key, a PS3 key or a script goes out without modifiers.
   */
  interface Props {
    code: string;
    disabled?: boolean;
    onchange: (code: string) => void;
  }

  let { code, disabled = false, onchange }: Props = $props();

  const chord = $derived(parseChord(code));
  const label = $derived(chordLabel(code));
  const offered = $derived(chord.key !== null);

  function toggle(modifier: BtModifier, on: boolean): void {
    const others = [...chord.modifiers].filter((held) => held !== modifier);
    onchange(withChord(code, new Set(on ? [...others, modifier] : others)));
  }
</script>

<div class="modifiers">
  <div class="chips" role="group" aria-label={t('commands.bt_modifiers')}>
    {#each BT_MODIFIERS as modifier (modifier)}
      <Chip
        variant="filter"
        label={t(MODIFIER_LABELS[modifier])}
        selected={chord.modifiers.has(modifier)}
        disabled={disabled || !offered}
        onchange={(on) => toggle(modifier, on)}
      />
    {/each}
  </div>
  <p class="note">
    {#if label}
      {t('commands.bt_chord', { chord: label })}
    {:else if code.trim() && !offered}
      {t('commands.bt_modifiers_none')}
    {:else}
      {t('commands.bt_modifiers_hint')}
    {/if}
  </p>
</div>

<style>
  .modifiers {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
  }

  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
