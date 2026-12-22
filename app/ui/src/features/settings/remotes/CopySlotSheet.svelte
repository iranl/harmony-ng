<script lang="ts">
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { SlotCopy } from '../../../lib/services/button-maps';
  import { isRemote, slotKind } from '../../../lib/services/rf-status';
  import type { RfSlot } from '../../../lib/services/types';
  import { slotLabel } from './slot-summary';

  /**
   * Copies another slot's mappings, its remote settings or both to this slot, on the Hub
   * (docs/UI_INVENTORY.md 11.3.04). The Hub writes this slot's map: the page reads it again.
   */
  interface Props {
    /** The slot the page edits, which the copy goes to. */
    slot: number;
    slots: readonly RfSlot[];
    targetHasScreen: boolean;
    /** The page has unsaved changes, which the copy drops. */
    dirty: boolean;
    busy: boolean;
    error: string | null;
    onsubmit: (from: number, copy: SlotCopy) => void;
    onclose: () => void;
  }

  let { slot, slots, targetHasScreen, dirty, busy, error, onsubmit, onclose }: Props = $props();

  const sources = $derived(slots.filter((candidate) => candidate.slot !== slot));
  let picked = $state<string | null>(null);
  // A paired remote is the likely source; an empty slot may still hold a map.
  const from = $derived(picked ?? String((sources.find(isRemote) ?? sources[0])?.slot ?? ''));
  const source = $derived(sources.find((candidate) => String(candidate.slot) === from));
  /** Settings come only from a paired screen remote, and go only to a screen remote. */
  const settingsOffered = $derived(
    targetHasScreen && source !== undefined && slotKind(source) === 'screen',
  );
  let copyMappings = $state(true);
  let copySettings = $state(false);
  const problem = $derived(
    !copyMappings && !(copySettings && settingsOffered) ? t('remote_map.copy_nothing') : null,
  );

  function submit(): void {
    if (problem) return;
    onsubmit(Number(from), {
      copyMappings,
      copySettings: copySettings && settingsOffered,
      targetHasScreen,
    });
  }
</script>

<FormSheet
  open
  title={t('remote_map.copy_title', { slot })}
  closeLabel={t('actions.close')}
  message={dirty ? t('remote_map.copy_drops_changes') : t('remote_map.copy_message')}
  submitLabel={t('remote_map.copy_submit')}
  {busy}
  error={problem ?? error}
  onsubmit={submit}
  {onclose}
>
  <SelectField
    disabled={busy}
    label={t('remote_map.copy_from')}
    value={from}
    options={sources.map((candidate) => ({
      value: String(candidate.slot),
      label: slotLabel(candidate),
    }))}
    onchange={(value) => (picked = value)}
  />
  <ul class="switches">
    <li>
      <SwitchRow
        disabled={busy}
        label={t('remote_map.copy_mappings')}
        bind:checked={copyMappings}
      />
    </li>
    {#if settingsOffered}
      <li>
        <SwitchRow
          disabled={busy}
          label={t('remote_map.copy_settings')}
          description={t('remote_map.copy_settings_detail')}
          bind:checked={copySettings}
        />
      </li>
    {:else if !targetHasScreen}
      <li class="note">{t('remote_map.copy_screenless')}</li>
    {/if}
  </ul>
</FormSheet>

<style>
  .switches {
    margin: 0;
    padding: 0;
    list-style: none;
  }

  .note {
    padding: var(--space-2) 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
