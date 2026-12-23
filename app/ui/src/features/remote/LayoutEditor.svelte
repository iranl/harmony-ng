<script lang="ts">
  import moreIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import Menu, { type MenuItem } from '../../lib/components/Menu.svelte';
  import SaveBar from '../../lib/components/SaveBar.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { guardUnsavedChanges } from '../../lib/router/router.svelte';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import {
    layoutKey,
    type LayoutButton,
    type RemoteLayout,
  } from '../../lib/services/remote-layouts';
  import { followStoredLayout } from '../../lib/services/stored-layout.svelte';
  import type { Device } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import { roleLabel, type KeyBindings, type KeyRole } from './keys';
  import {
    defaultOnScreenKeys,
    EDITABLE_KEYS,
    onScreenSlots,
    sameCommand,
    savedKey,
    savedKeypadKeys,
  } from './layout';
  import {
    asKey,
    editableGrid,
    keyCell,
    moved,
    withButton,
    withKey,
    withoutButton,
    type DefaultLayout,
    type Grid,
  } from './layout-edit';
  import SlotEditorSheet from './SlotEditorSheet.svelte';

  /**
   * The on-screen buttons editor of a remote (docs/UI_INVENTORY.md 3.07 to 3.13, UI_DESIGN 7.3):
   * add, change, move and clear the buttons of an activity's or a device's layout, then save it to
   * the Hub, take the Hub's back, or start again from the default. The layout stays the legacy
   * grid: the keys the keypad already has keep their place in it for the legacy remote. Where the
   * layout is the whole remote (`fallback.keypadCell`), each of those keys can be given another
   * command in its slot, or its default back (UI_INVENTORY 3.07, 3.08).
   */
  interface Props {
    scope: 'activity' | 'device';
    id: string;
    /** The scope's own devices, offered first for a new button. */
    devices: readonly Device[];
    /** Every device of the Hub. */
    inventory: readonly Device[];
    /**
     * The keys of the keypad and More keys before the layout's own: a button that sends one of
     * them is not listed.
     */
    bindings: KeyBindings;
    /** Those of `bindings` that the remotes' maps give (the Buttons step), to say where each is from. */
    mapped?: KeyBindings;
    /** The split layout: Playback has Replay and Skip, so they are not listed (kept in the grid). */
    split?: boolean;
    fallback: DefaultLayout;
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    hub?: Pick<HubStore, 'configChanged' | 'staleFiles' | 'markFresh'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    /** The layout the Hub holds once saved. */
    onsaved?: (layout: RemoteLayout | undefined) => void;
    onclose: () => void;
  }

  let {
    scope,
    id,
    devices,
    inventory,
    bindings,
    mapped = {},
    split = false,
    fallback,
    http = appHubHttp,
    hub,
    snackbar = appSnackbar(),
    onsaved,
    onclose,
  }: Props = $props();

  const uid = $props.id();
  const morePaths = phosphorPaths(moreIcon);
  const key = $derived(layoutKey(scope, id));

  /** The grid as read, cleaned of buttons whose device or command is gone. */
  let base = $state.raw<Grid | null>(null);
  let draft = $state.raw<Grid | null>(null);
  /** Buttons cleared on reading because their device or command is gone (3.13). */
  let dropped = $state(0);
  let saving = $state(false);
  /** The button being edited, in its slot (null for a new one), or a key (`role`) in its slot. */
  let editing = $state<
    | { slot: number | null; opened: LayoutButton | null; role?: undefined }
    | { slot: number; opened: LayoutButton; role: KeyRole }
    | null
  >(null);
  let confirmingClose = $state(false);
  /** The question asked before a save replaces a layout saved elsewhere. */
  let confirmingReplace = $state(false);

  const keypadCell = $derived(fallback.keypadCell);
  /** The keys the draft changes, which come before the others (docs/UI_DESIGN.md 7.3). */
  const saved = $derived(draft && keypadCell ? savedKeypadKeys(draft, inventory, keypadCell) : {});
  const keys = $derived<KeyBindings>({ ...bindings, ...saved });
  const slots = $derived(draft ? onScreenSlots(draft, inventory, keys, { split, keypadCell }) : []);
  /** What More keys shows when no button is listed. */
  const defaults = $derived(defaultOnScreenKeys(keys, split).map((key) => key.label));
  const full = $derived(draft !== null && !draft.includes(null));
  // A grid cleaned on reading is saved clean, even when nothing else changed.
  const dirty = $derived(
    draft !== null && (dropped > 0 || JSON.stringify(draft) !== JSON.stringify(base)),
  );

  guardUnsavedChanges(() => dirty, { saving: () => saving });

  /** The layout as the Hub holds it: its other fields go back with the grid. */
  // svelte-ignore state_referenced_locally
  const stored = followStoredLayout({
    http,
    key: () => key,
    busy: () => dirty || saving || editing !== null,
    show: (layout) => {
      const read = editableGrid(layout?.grid, inventory, fallback);
      base = draft = read.grid;
      dropped = read.dropped;
    },
    hub,
  });
  stored.load();

  /**
   * Saves the draft as it is now: an edit made while the Hub answers stays unsaved. A draft that
   * is the default is saved as no layout, so the remote follows its devices again. A layout saved
   * elsewhere meanwhile is replaced only once the user said so (`replace`).
   */
  async function save(replace = false): Promise<void> {
    if (!draft || saving) return;
    const sent = draft;
    const toDefault = JSON.stringify(sent) === JSON.stringify(fallback.grid());
    saving = true;
    try {
      const layout = toDefault ? null : { ...stored.opened, grid: sent };
      if (!(await stored.save(layout, replace))) {
        confirmingReplace = true;
        return;
      }
      base = sent;
      dropped = 0;
      snackbar.show(t('remote_edit.saved'));
      onsaved?.(stored.opened);
    } catch (error) {
      showFailure(snackbar, t('remote_edit.save_failed', { error: errorMessage(error) }));
    } finally {
      saving = false;
    }
  }

  function close(): void {
    if (dirty) confirmingClose = true;
    else onclose();
  }

  const nameOf = (button: LayoutButton) =>
    inventory.find((device) => device.id === String(button.deviceId))?.name ?? button.deviceId;

  function menuItems(index: number): MenuItem[] {
    return [
      { id: 'edit', label: t('remote_edit.edit') },
      { id: 'up', label: t('remote_edit.move_up'), disabled: index === 0 },
      { id: 'down', label: t('remote_edit.move_down'), disabled: index === slots.length - 1 },
      { id: 'remove', label: t('remote_edit.remove') },
    ];
  }

  function onaction(index: number, action: string): void {
    if (!draft) return;
    const slot = slots[index]!;
    if (action === 'edit') editing = { slot, opened: draft[slot] ?? null };
    else if (action === 'up' || action === 'down')
      draft = moved(draft, slots, index, action === 'up' ? -1 : 1);
    else draft = withoutButton(draft, slot);
  }

  function put(button: LayoutButton): void {
    if (draft && editing) draft = withButton(draft, editing.slot, button) ?? draft;
    editing = null;
  }

  /** Where a key's command comes from, in the order the remote looks (section 7.3). */
  function keySource(role: KeyRole): string {
    if (saved[role]) return t('remote_edit.key_saved');
    return t(mapped[role] ? 'remote_edit.key_buttons_step' : 'remote_edit.key_found');
  }

  /**
   * What a key's row says it sends: device, command, and the caption it shows in place of its
   * name when that is not the command's name, said already.
   */
  function keySends(role: KeyRole): string {
    const binding = keys[role];
    if (!binding) return t('remote_edit.key_none');
    const { device, command, label } = binding;
    const own = label !== undefined && label !== command.name;
    const shows = own ? [t('remote_edit.key_shows', { label })] : [];
    return [`${device.name} › ${command.name}`, ...shows, keySource(role)].join(' · ');
  }

  function keyItems(role: KeyRole): MenuItem[] {
    return [
      { id: 'edit', label: t('remote_edit.edit') },
      { id: 'reset', label: t('remote_edit.key_reset'), disabled: !saved[role] },
    ];
  }

  function onkey(role: KeyRole, slot: number, action: string): void {
    if (!draft) return;
    if (action === 'reset') {
      draft = withKey(draft, slot, fallback.grid()[slot] ?? null, false) ?? draft;
      return;
    }
    const own = saved[role] ? draft[slot]! : null;
    editing = { slot, role, opened: keyCell(slot, own, keys[role], String(devices[0]?.id ?? '')) };
  }

  /**
   * A key saved from its editor (`opened`, the cell its sheet started from); a button in its slot
   * moves to a free one, when there is one. A key that still sends what it sent, its label field
   * as it opened, is left as it was: one that was not saved stays unsaved, so it keeps following
   * the Buttons step, even with a command that is none of its own. keyCell() opens a key without
   * the slot's legacy caption, so the field holds the admin's own label only.
   */
  function putKey(role: KeyRole, slot: number, opened: LayoutButton, button: LayoutButton): void {
    editing = null;
    if (!draft) return;
    const now = keys[role];
    const built = savedKey(button, inventory)?.binding;
    // The form trims its label: a stored one with spaces around it is the same label.
    const relabelled = (button.label ?? '') !== (opened.label?.trim() ?? '');
    if (now && built && sameCommand(built, now) && !relabelled) return;
    const next = withKey(draft, slot, asKey(button, role), slots.includes(slot));
    if (next) draft = next;
    else showFailure(snackbar, t('remote_edit.full'));
  }
</script>

<section class="editor" aria-labelledby="layout-editor-title">
  <header class="head">
    <h2 id="layout-editor-title">{t('remote_edit.title')}</h2>
    <!-- Until the Hub answers a save, the changes it carries would read as unsaved. -->
    <Button variant="text" disabled={saving} onclick={close}>{t('remote_edit.done')}</Button>
  </header>
  <p class="note">{t('remote_edit.help')}</p>

  {#if stored.loadError}
    <Banner
      tone="error"
      message={t('remote.layout_failed', { error: stored.loadError })}
      action={{ label: t('actions.retry'), onclick: () => stored.load() }}
    />
  {:else if draft}
    {#if stored.changedElsewhere}
      <Banner
        tone="warning"
        message={t('remote_edit.changed_elsewhere')}
        action={{ label: t('remote_edit.reload'), busy: saving, onclick: () => stored.load() }}
      />
    {/if}
    {#if dropped > 0}
      <Banner tone="info" message={t('remote_edit.dropped', { count: dropped })} />
    {/if}
    {#if slots.length === 0}
      <p class="note">
        {defaults.length > 0
          ? t('remote_edit.none_default', { keys: defaults.join(', ') })
          : t('remote_edit.none')}
      </p>
    {:else}
      <ListGroup label={t('remote.on_screen_buttons')}>
        {#each slots as slot, index (slot)}
          {@const button = draft[slot]!}
          <ListRow
            title={button.label || button.command}
            subtitle={`${nameOf(button)} › ${button.command}`}
            onclick={() => onaction(index, 'edit')}
          >
            {#snippet trailing()}
              <Menu
                label={t('remote_edit.more', { name: button.label || button.command })}
                items={menuItems(index)}
                onselect={(action) => onaction(index, action)}
              >
                {#snippet trigger()}<Icon paths={morePaths} size={20} />{/snippet}
              </Menu>
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>
    {/if}
    <div class="actions">
      <Button
        size="small"
        variant="tonal"
        disabled={full}
        onclick={() => (editing = { slot: null, opened: null })}
      >
        {t('remote_edit.add')}
      </Button>
      <Button size="small" variant="text" onclick={() => (draft = fallback.grid())}>
        {t('remote_edit.reset')}
      </Button>
    </div>
    {#if full}
      <p class="note">{t('remote_edit.full')}</p>
    {/if}
    {#if keypadCell}
      <!-- The editor's title is its h2: the keys are a section of it. -->
      <SectionLabel label={t('remote_edit.keypad_keys')} id={`${uid}-keys`} level={3} />
      <p class="note">{t('remote_edit.keypad_help')}</p>
      <ListGroup labelledby={`${uid}-keys`}>
        {#each EDITABLE_KEYS as [role, slot] (role)}
          {@const name = roleLabel(role)}
          <ListRow title={name} subtitle={keySends(role)} onclick={() => onkey(role, slot, 'edit')}>
            {#snippet trailing()}
              <Menu
                label={t('remote_edit.more', { name })}
                items={keyItems(role)}
                onselect={(action) => onkey(role, slot, action)}
              >
                {#snippet trigger()}<Icon paths={morePaths} size={20} />{/snippet}
              </Menu>
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>
    {/if}
    <SaveBar label={t('remote_edit.save')} {dirty} {saving} onsave={() => void save()}>
      {#snippet secondary(off)}
        <Button variant="text" disabled={off || !dirty} onclick={() => stored.load()}>
          {t('remote_edit.restore')}
        </Button>
      {/snippet}
    </SaveBar>
  {/if}
</section>

{#if editing?.role !== undefined}
  {@const { role, slot, opened } = editing}
  <SlotEditorSheet
    button={opened}
    {role}
    {devices}
    {inventory}
    onsave={(button) => putKey(role, slot, opened, button)}
    onclose={() => (editing = null)}
  />
{:else if editing}
  <SlotEditorSheet
    button={editing.opened}
    {devices}
    {inventory}
    shown={(button) => onScreenSlots([button], inventory, keys, { split }).length > 0}
    onsave={put}
    onclose={() => (editing = null)}
  />
{/if}

<Dialog
  open={confirmingClose}
  destructive
  title={t('unsaved.title')}
  message={t('remote_edit.unsaved')}
  confirmLabel={t('unsaved.discard')}
  cancelLabel={t('unsaved.keep_editing')}
  onconfirm={() => {
    confirmingClose = false;
    onclose();
  }}
  oncancel={() => (confirmingClose = false)}
/>

<Dialog
  open={confirmingReplace}
  destructive
  title={t('remote_edit.replace_title')}
  message={t('remote_edit.replace_message')}
  confirmLabel={t('remote_edit.replace')}
  cancelLabel={t('unsaved.keep_editing')}
  onconfirm={() => {
    confirmingReplace = false;
    void save(true);
  }}
  oncancel={() => (confirmingReplace = false)}
/>

<style>
  .editor {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
  }

  .head h2 {
    margin: 0;
    font-size: var(--size-sheet-title);
    font-weight: 500;
  }

  .actions {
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
