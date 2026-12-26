<script lang="ts">
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import type { SlotCopy } from '../../../lib/services/button-maps';
  import { isRemote, slotKind } from '../../../lib/services/rf-status';
  import type { RfSlot } from '../../../lib/services/types';
  import type { KeyCopy, SkipReason } from '../../remote/key-copy';
  import { roleLabel, type KeyRole } from '../../remote/keys';
  import { slotLabel } from './slot-summary';

  /**
   * "Copy from" of a remote's page and of the web remote's editor (docs/UI_INVENTORY.md 11.3.04).
   * From slot to slot, the Hub copies the mappings, the remote settings or both, and the page reads
   * its map again. Between the web remote and a physical one, the keys both have go into the editor
   * (docs/BUTTON_EDITING_DESIGN.md 4.5): the sheet says first which ones change.
   */
  interface Props {
    /** The slot the copy goes to; null for the web remote. */
    slot: number | null;
    /** The slots to copy from, among which the target's own is left out. */
    slots: readonly RfSlot[];
    /** The activity whose web remote can be copied; null for none. */
    web?: string | null;
    targetHasScreen?: boolean;
    /** The page has unsaved changes, which a slot's copy drops. */
    dirty?: boolean;
    busy?: boolean;
    error?: string | null;
    /** Why the keys could not be read. */
    keysError?: string | null;
    /** What copying the keys of a slot, or of the web remote (null), does; null until it is read. */
    keyCopy: (from: number | null) => KeyCopy | null;
    onsubmit?: (from: number, copy: SlotCopy) => void;
    /** Puts the keys of a slot, or of the web remote (null), in the editor. */
    onkeys: (from: number | null) => void;
    onclose: () => void;
  }

  let {
    slot,
    slots,
    web = null,
    targetHasScreen = false,
    dirty = false,
    busy = false,
    error = null,
    keysError = null,
    keyCopy,
    onsubmit,
    onkeys,
    onclose,
  }: Props = $props();

  const WEB = 'web';
  const sources = $derived(slots.filter((candidate) => candidate.slot !== slot));
  const options = $derived([
    ...(web === null ? [] : [{ value: WEB, label: t('remote_map.copy_web', { activity: web }) }]),
    ...sources.map((each) => ({ value: String(each.slot), label: slotLabel(each) })),
  ]);
  let picked = $state<string | null>(null);
  // A paired remote is the likely source, then the web remote; an empty slot may still hold a map.
  const from = $derived(
    options.find(({ value }) => value === picked)?.value ??
      String(sources.find(isRemote)?.slot ?? options[0]?.value ?? ''),
  );
  const source = $derived(sources.find((candidate) => String(candidate.slot) === from));
  /** The keys go into the editor; otherwise the Hub copies the slot. */
  const byKeys = $derived(slot === null || from === WEB);
  const fromSlot = $derived(from === WEB ? null : Number(from));
  const copy = $derived(byKeys ? keyCopy(fromSlot) : null);
  /** Settings come only from a paired screen remote, and go only to a screen remote. */
  const settingsOffered = $derived(
    targetHasScreen && source !== undefined && slotKind(source) === 'screen',
  );
  let copyMappings = $state(true);
  let copySettings = $state(false);
  const problem = $derived.by(() => {
    if (byKeys) return copy?.changed.length === 0 ? t('remote_map.copy_keys_none') : null;
    return !copyMappings && !(copySettings && settingsOffered)
      ? t('remote_map.copy_nothing')
      : null;
  });
  const message = $derived.by(() => {
    if (byKeys) return t('remote_map.copy_keys_message');
    return dirty ? t('remote_map.copy_drops_changes') : t('remote_map.copy_message');
  });

  const SKIPPED: Record<SkipReason, MessageKey> = {
    source: 'remote_map.copy_skipped_source',
    kept: 'remote_map.copy_skipped_kept',
    absent: 'remote_map.copy_skipped_absent',
  };
  const names = (roles: readonly KeyRole[]) => roles.map(roleLabel).join(', ');
  /** The keys that change, those that send the same already, then those skipped, by reason. */
  const lines = $derived.by(() => {
    if (!copy) return [];
    const { changed, same, skipped } = copy;
    const line = (key: MessageKey, roles: readonly KeyRole[]) =>
      roles.length > 0 ? [t(key, { count: roles.length, keys: names(roles) })] : [];
    return [
      ...line('remote_map.copy_keys_changed', changed),
      ...line('remote_map.copy_keys_same', same),
      ...(Object.keys(SKIPPED) as SkipReason[]).flatMap((why) => line(SKIPPED[why], skipped[why])),
    ];
  });

  function submit(): void {
    if (problem) return;
    if (byKeys) {
      if (copy) onkeys(fromSlot);
      return;
    }
    onsubmit?.(Number(from), {
      copyMappings,
      copySettings: copySettings && settingsOffered,
      targetHasScreen,
    });
  }
</script>

<FormSheet
  open
  title={slot === null ? t('remote_map.copy_web_title') : t('remote_map.copy_title', { slot })}
  closeLabel={t('actions.close')}
  {message}
  submitLabel={t('remote_map.copy_submit')}
  busy={busy || (byKeys && !copy && !keysError)}
  error={problem ?? (byKeys ? keysError : error)}
  onsubmit={submit}
  {onclose}
>
  <SelectField
    disabled={busy}
    label={t('remote_map.copy_from')}
    value={from}
    {options}
    onchange={(value) => (picked = value)}
  />
  {#if byKeys}
    <ul class="keys" aria-live="polite">
      {#each lines as line (line)}<li>{line}</li>{/each}
    </ul>
  {:else}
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
  {/if}
</FormSheet>

<style>
  .switches,
  .keys {
    margin: 0;
    padding: 0;
    list-style: none;
  }

  .keys {
    display: grid;
    gap: var(--space-2);
    font-size: var(--size-body);
  }

  .note {
    padding: var(--space-2) 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
