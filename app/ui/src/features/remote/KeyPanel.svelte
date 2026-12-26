<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import SwitchRow from '../../lib/components/SwitchRow.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../lib/i18n/index.svelte';
  import { commandIndex, commandOf, commandSlot } from '../../lib/services/devices';
  import CommandPicker from '../devices/CommandPicker.svelte';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import { haValueSpec, nameWithStep } from '../devices/ha-value';
  import SendStatus from '../devices/SendStatus.svelte';
  import { bindingRepeats, KEY_COLOURS, roleLabel, type RemoteKey } from './keys';
  import KeyValue from './KeyValue.svelte';
  import type { ActivityKeys } from './mapped-keys';
  import {
    BELOW,
    BUTTON_VARIANTS,
    cellAt,
    freeSlot,
    hasFreeBelow,
    isChanged,
    lastSlot,
    sectionOf,
    swapped,
    unplacedRoles,
    withCell,
    withCommand,
    withFields,
    withHiddenBlock,
    withMovedSection,
    withNewRow,
    withoutSection,
    withTitle,
    placeId,
    type Place,
    type Slot,
  } from './web-edit';
  import type { WebEditor } from './web-editor.svelte';
  import { currentCell, sectionTitle, type WebKey } from './web-layout';

  /**
   * What is selected on the remote being edited, and all that can be changed of it
   * (docs/BUTTON_EDITING_DESIGN.md 2.3): a key, an empty slot, a section or the block. Each
   * change shows on the remote at once.
   */
  interface Props {
    editor: WebEditor;
    keys: ActivityKeys;
    /** The key selected, as the remote shows it. */
    shown: RemoteKey | null;
    sender: CommandSender;
    /** What is selected moved: it is said to screen readers. */
    onmoved: () => void;
    /** What was here is gone. */
    onremoved: (place: Place) => void;
  }

  let { editor, keys, shown, sender, onmoved, onremoved }: Props = $props();

  const place = $derived(editor.selected);
  const layout = $derived(editor.layout);
  const cell = $derived.by(() => {
    const stored = place && cellAt(layout, place);
    return stored && currentCell(stored, keys.devices);
  });
  const slot = $derived(place?.kind === 'slot' ? place : null);

  const offered = $derived([
    ...keys.own,
    ...keys.devices.filter(({ id }) => !keys.own.some((device) => device.id === id)),
  ]);
  const binding = $derived(shown?.binding ?? null);
  const current = $derived(
    binding
      ? {
          deviceId: binding.device.id,
          slot: commandIndex(binding.device.commands.map(commandOf), {
            command: binding.command.name,
            ...commandSlot(binding.command),
          }),
        }
      : { deviceId: String(cell?.deviceId ?? ''), slot: -1 },
  );
  const valueSpec = $derived(
    cell?.command && binding ? haValueSpec(binding.device, binding.command, keys.devices) : null,
  );
  const unplaced = $derived(
    slot && !cell ? unplacedRoles(layout).filter((role) => keys.bindings[role]) : [],
  );

  /** Where the command comes from, in the order the remote looks (docs/UI_DESIGN.md 7.3). */
  const source = $derived.by(() => {
    if (!binding) return t(cell?.command ? 'remote_edit.key_gone' : 'remote_edit.key_none');
    const from = `${binding.device.name} › ${nameWithStep(binding.command.name, valueSpec, binding.by)}`;
    if (!shown?.role || !cell) return from;
    if (cell.command) return `${from} · ${t('remote_edit.key_saved')}`;
    return `${from} · ${t(
      keys.mapped.keys[shown.role] ? 'remote_edit.key_buttons_step' : 'remote_edit.key_found',
    )}`;
  });

  const VARIANT_LABELS: Record<(typeof BUTTON_VARIANTS)[number], MessageKey> = {
    '': 'remote_edit.variant_dark',
    primary: 'remote_edit.variant_primary',
    accent: 'remote_edit.variant_accent',
    warning: 'remote_edit.variant_warning',
    danger: 'remote_edit.variant_danger',
  };
  const coloured = $derived(slot && !KEY_COLOURS.some((colour) => colour === shown?.role));
  const sectionOptions = $derived([
    ...(slot?.section === BELOW || hasFreeBelow(layout)
      ? [{ value: BELOW, label: t('remote.below_arrows') }]
      : []),
    ...layout.sections.map((section, index) => ({
      value: String(index),
      label: sectionTitle(section) ?? t('remote_edit.untitled_section'),
    })),
  ]);
  const hold = $derived(cell?.holdRepeat === undefined ? '' : cell.holdRepeat ? 'on' : 'off');

  function put(next: WebKey | null, merge?: string): void {
    if (place) editor.change(withCell(layout, place, next), place, merge);
  }

  function set(fields: Partial<WebKey>, merge?: string): void {
    if (cell) put(withFields(cell, fields), merge);
  }

  function move(to: Slot): void {
    if (!slot) return;
    editor.change(swapped(layout, slot, to), to);
    onmoved();
  }

  function moveSection(section: number, by: -1 | 1): void {
    editor.change(withMovedSection(layout, section, by), {
      kind: 'section',
      section: section + by,
    });
    onmoved();
  }

  function remove(): void {
    if (!place) return;
    const removed = place;
    const next =
      place.kind === 'section'
        ? withoutSection(layout, place.section)
        : withCell(layout, place, null);
    editor.change(next, null);
    onremoved(removed);
  }

  function tryIt(): void {
    if (!binding || !shown) return;
    const { device, command, value, by } = binding;
    void sender.send(device, command, { label: shown.label, value, by });
  }
</script>

<div class="panel">
  {#if place?.kind === 'block'}
    <SwitchRow
      label={t('remote_edit.show_block')}
      bind:checked={() => !layout.block.hidden, (on) => editor.change(withHiddenBlock(layout, !on))}
    />
  {:else if place?.kind === 'section'}
    {@const { section } = place}
    <TextField
      label={t('remote_edit.section_title')}
      autocomplete="off"
      bind:value={
        () => layout.sections[section]!.title ?? sectionTitle(layout.sections[section]!) ?? '',
        (title) => editor.change(withTitle(layout, section, String(title)), place, 'title')
      }
    />
    {@render moves(
      section > 0,
      () => moveSection(section, -1),
      section < layout.sections.length - 1,
      () => moveSection(section, 1),
    )}
    <div class="actions">
      <Button
        size="small"
        variant="tonal"
        onclick={() => editor.change(withNewRow(layout, section))}
      >
        {t('remote_edit.add_row')}
      </Button>
      <Button size="small" variant="text" onclick={remove}>
        {t('remote_edit.remove_section')}
      </Button>
    </div>
  {:else if place}
    {#if cell}<p class="note">{source}</p>{/if}
    {#if unplaced.length > 0}
      <section>
        <SectionLabel label={t('remote_edit.unplaced')} level={3} />
        <div class="actions">
          {#each unplaced as role (role)}
            <Button size="small" variant="tonal" onclick={() => put({ key: role })}>
              {roleLabel(role)}
            </Button>
          {/each}
        </div>
      </section>
    {/if}
    {#key placeId(place)}
      <CommandPicker
        devices={offered}
        inventory={keys.devices}
        {current}
        onpick={(match) => put(withCommand(cell, match))}
      />
    {/key}
    {#if cell}
      {#key placeId(place)}
        <KeyValue
          spec={valueSpec}
          stored={{ value: cell.value, by: cell.by }}
          revision={editor.changed}
          onvalue={(fixed) => set({ value: undefined, by: undefined, ...fixed }, 'value')}
        />
      {/key}
      <TextField
        label={t('screen_buttons.label')}
        placeholder={shown?.label}
        hint={cell.key ? t('remote_edit.key_label_hint') : undefined}
        autocomplete="off"
        bind:value={
          () => String(cell.label ?? ''),
          (label) => set({ label: String(label) || undefined }, 'label')
        }
      />
      {#if coloured}
        <SelectField
          label={t('remote_edit.variant')}
          bind:value={
            () => BUTTON_VARIANTS.find((each) => each === cell.variant) ?? '',
            (variant) => set({ variant: variant || undefined })
          }
          options={BUTTON_VARIANTS.map((value) => ({ value, label: t(VARIANT_LABELS[value]) }))}
        />
      {/if}
      {#if slot}
        <SelectField
          label={t('remote_edit.hold_repeat')}
          bind:value={
            () => hold, (next) => set({ holdRepeat: next === '' ? undefined : next === 'on' })
          }
          options={[
            {
              value: '',
              label: t(
                binding && bindingRepeats(binding, shown?.label, keys.devices)
                  ? 'remote_edit.hold_auto_repeat'
                  : 'remote_edit.hold_auto_single',
              ),
            },
            { value: 'on', label: t('remote_edit.hold_on') },
            { value: 'off', label: t('remote_edit.hold_off') },
          ]}
        />
        {@render moves(
          slot.slot > 0,
          () => move({ ...slot, slot: slot.slot - 1 }),
          slot.slot < lastSlot(layout, slot.section),
          () => move({ ...slot, slot: slot.slot + 1 }),
        )}
        <SelectField
          label={t('remote_edit.section')}
          bind:value={
            () => String(slot.section), (section) => move(freeSlot(layout, sectionOf(section)))
          }
          options={sectionOptions}
        />
      {/if}
      <div class="actions">
        <Button size="small" variant="tonal" disabled={!binding} onclick={tryIt}>
          {t('remote_edit.try_it')}
        </Button>
        {#if cell.key}
          <Button
            size="small"
            variant="text"
            disabled={!isChanged(cell)}
            onclick={() => put({ key: cell.key })}
          >
            {t('remote_edit.key_reset')}
          </Button>
        {/if}
        {#if slot}
          <Button size="small" variant="text" onclick={remove}>{t('remote_edit.remove')}</Button>
        {/if}
      </div>
      <SendStatus {sender} />
    {/if}
  {/if}
</div>

{#snippet moves(canEarlier: boolean, earlier: () => void, canLater: boolean, later: () => void)}
  <div class="actions">
    <Button
      size="small"
      variant="tonal"
      aria-disabled={!canEarlier}
      onclick={() => canEarlier && earlier()}
    >
      {t('remote_edit.move_earlier')}
    </Button>
    <Button
      size="small"
      variant="tonal"
      aria-disabled={!canLater}
      onclick={() => canLater && later()}
    >
      {t('remote_edit.move_later')}
    </Button>
  </div>
{/snippet}

<style>
  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
