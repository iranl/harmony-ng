<script lang="ts">
  import Chip from '../../lib/components/Chip.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { BtHostKeys } from '../../lib/services/bluetooth';
  import { BT_MODIFIERS, MODIFIER_LABELS, type BtModifier } from '../remote/bt-keys';
  import { chordLabel, parseChord, withChord } from './bt-chord';

  /**
   * Ctrl, Shift, Alt and Win for the code of a Bluetooth command: each a toggle that rewrites the
   * code (`ctrl+shift+t`), with the chord it sends. Offered for a keyboard key only: a consumer
   * (media) key, a PS3 key or a script goes out without modifiers, and so does every key to a PS3
   * host or a host without the keyboard page (`send_host_keyboard_report`, bt_hid.c).
   */
  interface Props {
    code: string;
    /** Which keys the device's host takes ({@link btHostKeys}). */
    hostKeys?: BtHostKeys;
    onchange: (code: string) => void;
  }

  let { code, hostKeys = 'keyboard', onchange }: Props = $props();

  const chord = $derived(parseChord(code));
  const label = $derived(chordLabel(code));
  const hostTakes = $derived(hostKeys === 'keyboard');
  const offered = $derived(chord.key !== null && hostTakes);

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
        disabled={!offered}
        onchange={(on) => toggle(modifier, on)}
      />
    {/each}
  </div>
  <p class="note">
    {#if !hostTakes}
      {t(hostKeys === 'ps3' ? 'commands.bt_modifiers_ps3' : 'commands.bt_modifiers_media')}
    {:else if label}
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

  /* A wrapped row needs 16 px between rows, or a chip's touch area overlaps the next (Chip.svelte) */
  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-4) var(--space-2);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
