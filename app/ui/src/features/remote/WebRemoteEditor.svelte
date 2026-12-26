<script lang="ts">
  import redoIcon from '@phosphor-icons/core/assets/regular/arrow-clockwise.svg?raw';
  import undoIcon from '@phosphor-icons/core/assets/regular/arrow-counter-clockwise.svg?raw';
  import editIcon from '@phosphor-icons/core/assets/regular/pencil-simple.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import { tick, untrack } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { getRouter, guardUnsavedChanges } from '../../lib/router/router.svelte';
  import type { ScreenProps } from '../../lib/router/routes';
  import {
    getActivityControl,
    type ActivityControl,
  } from '../../lib/services/activity-control.svelte';
  import { appHubHttp, appInventory } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import { LayoutsTooLargeError, type RemoteLayout } from '../../lib/services/remote-layouts';
  import { followStoredLayouts } from '../../lib/services/stored-layouts.svelte';
  import { errorMessage } from '../../lib/util/errors';
  import { CommandSender } from '../devices/command-sender.svelte';
  import InventoryGate from '../devices/InventoryGate.svelte';
  import { emptyButtonMap } from '../settings/remotes/button-map';
  import CopySlotSheet from '../settings/remotes/CopySlotSheet.svelte';
  import BelowKeys from './BelowKeys.svelte';
  import Dpad from './Dpad.svelte';
  import { copyToWeb, type KeyCopy } from './key-copy';
  import { KeyDrag } from './key-drag.svelte';
  import KeyFace, { type KeyShape } from './KeyFace.svelte';
  import KeyGrid from './KeyGrid.svelte';
  import KeyPanel from './KeyPanel.svelte';
  import type { RemoteKey } from './keys';
  import { activityKeys, readEveryRemote, readRemotes, type PairedRemote } from './mapped-keys';
  import RemoteFrame from './RemoteFrame.svelte';
  import VolumeKeys from './VolumeKeys.svelte';
  import {
    BELOW,
    cellAt,
    placeId,
    samePlace,
    slotCount,
    swapped,
    withNewSection,
    type Place,
    type Slot,
  } from './web-edit';
  import { recordKey, toStore, WebEditor } from './web-editor.svelte';
  import { webRemote, type WebLayout } from './web-layout';
  import { expandedWindow, panelWindow } from './wide-window.svelte';

  /**
   * The web remote of an activity as its own editor (docs/BUTTON_EDITING_DESIGN.md 2.3): the
   * remote as it is, where a press selects a key instead of sending it, an edit bar over it, and
   * the panel of what is selected beside it, or in a sheet. It stays on its activity whatever
   * runs, and nothing reaches the Hub before Save.
   */
  interface Props extends ScreenProps {
    control?: Pick<ActivityControl, 'activities'>;
    hub?: Pick<HubStore, 'connection' | 'configChanged' | 'staleFiles' | 'markFresh'>;
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'follow' | 'load'>;
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    sender?: CommandSender;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    params,
    control = getActivityControl(),
    hub = getHub(),
    inventory = appInventory(),
    http = appHubHttp,
    sender = new CommandSender(http),
    snackbar = appSnackbar(),
  }: Props = $props();

  const router = getRouter();
  const uid = $props.id();
  const wide = expandedWindow();
  const beside = panelWindow();

  // svelte-ignore state_referenced_locally
  inventory.follow();
  let remotes = $state.raw<PairedRemote[] | null>(null);
  const maps = $derived(remotes?.map(({ map }) => map));
  async function loadRemotes(): Promise<void> {
    remotes = await readRemotes(http);
  }
  void loadRemotes();
  // svelte-ignore state_referenced_locally
  const stored = followStoredLayouts({ http, hub, edited: () => Object.keys(editor.changed) });

  const activity = $derived(control.activities?.find(({ id }) => id === editor.activityId));
  const keys = $derived(
    activity ? activityKeys(activity, inventory.devices ?? [], maps ?? []) : null,
  );
  const editor: WebEditor = new WebEditor(
    () => stored,
    () => keys ?? { bindings: {}, devices: [] },
  );
  stored.load();
  $effect.pre(() => {
    const { id = '' } = params;
    untrack(() => editor.show(id));
  });

  let saving = $state(false);
  let confirmingReplace = $state(false);
  guardUnsavedChanges(() => editor.dirty, { saving: () => saving });

  const remote = $derived(keys && webRemote(editor.layout, keys));
  /** Whole rows, whose empty slots take a key. */
  const sections = $derived(
    (remote?.sections ?? []).map(({ title, keys }) => ({
      title,
      keys: Array.from({ length: slotCount(keys) }, (_, slot) => keys[slot] ?? null),
    })),
  );
  const keyIn = ({ section, slot }: Slot): RemoteKey | null =>
    (section === BELOW ? remote?.below : sections[section]?.keys)?.[slot] ?? null;
  const shown = $derived.by((): RemoteKey | null => {
    const place = editor.selected;
    if (place?.kind === 'key') return remote?.block?.[place.role] ?? null;
    return place?.kind === 'slot' ? keyIn(place) : null;
  });

  let root = $state<HTMLElement>();
  let panelTitle = $state<HTMLElement>();
  let barHeight = $state(0);
  /** The sheet of the selected key; the column needs no opening. */
  let sheetOpen = $state(false);
  /** What a move, an undo or a redo did, for screen readers. */
  let announced = $state('');

  const titleOf = (section: Slot['section']) =>
    section === BELOW
      ? t('remote.below_arrows')
      : (sections[section]?.title ?? t('remote_edit.untitled_section'));

  /** What is at a place: a key's caption, a section's title. */
  function nameOf(place: Place): string {
    if (place.kind === 'block') return t('remote_edit.block');
    if (place.kind === 'section') return titleOf(place.section);
    return shown?.label ?? t('remote_edit.empty_slot');
  }

  const slotName = (name: string, { section, slot }: Slot) =>
    t('remote_edit.place', { name, section: titleOf(section), place: slot + 1 });

  function keyName({ label, binding }: RemoteKey): string {
    return binding
      ? [label, binding.device.name, binding.command.name].join(', ')
      : `${label}, ${t('remote_edit.key_none')}`;
  }

  function announce(): void {
    const place = editor.selected;
    if (!place) announced = activity?.name ?? '';
    else announced = place.kind === 'slot' ? slotName(nameOf(place), place) : nameOf(place);
  }

  async function select(place: Place): Promise<void> {
    editor.select(place);
    sheetOpen = true;
    await tick();
    if (beside.current) panelTitle?.focus({ preventScroll: true });
  }

  /** Gives the focus to a place of the remote, or to the page when it has it no more. */
  async function focusPlace(place: Place | null): Promise<void> {
    sheetOpen = false;
    await tick();
    const at = place && root?.querySelector<HTMLElement>(`[data-place="${placeId(place)}"]`);
    (at || root?.querySelector<HTMLElement>('h1'))?.focus();
  }

  const drag = new KeyDrag((from, to) => {
    if (samePlace(from, to)) return void select(from);
    // The layout may have changed under the drag.
    if (!cellAt(editor.layout, from)) return;
    editor.change(swapped(editor.layout, from, to), to);
    announce();
    void focusPlace(to);
  });
  $effect(() => () => drag.cancel());
  const dragged = $derived.by(() => {
    const at = drag.dragged;
    const key = at && keyIn(at.from);
    return key ? { ...at, key } : null;
  });

  function addSection(): void {
    const place: Place = { kind: 'section', section: editor.layout.sections.length };
    editor.change(withNewSection(editor.layout), place);
    void select(place);
  }

  /** The paired remotes with keys to copy from. */
  const sources = $derived((remotes ?? []).filter(({ map }) => !emptyButtonMap(map)));
  let copying = $state(false);
  /** Every map is read as the sheet opens: a copy made without one could leave out a key it sets. */
  let mapsRead = $state(false);
  let mapsError = $state<string | null>(null);
  let mapReads = 0;

  async function openCopy(): Promise<void> {
    const run = ++mapReads;
    mapsRead = false;
    mapsError = null;
    copying = true;
    try {
      const read = await readEveryRemote(http);
      if (run !== mapReads) return;
      remotes = read;
      mapsRead = true;
      if (sources.length === 0) mapsError = t('remote_map.copy_empty');
    } catch (error) {
      if (run === mapReads) {
        mapsError = t('activity_editor.remotes_unreadable', { reason: errorMessage(error) });
      }
    }
  }

  function keyCopy(from: number | null): KeyCopy<WebLayout> | null {
    if (!mapsRead) return null;
    const source = sources.find(({ slot }) => slot.slot === from);
    return source && keys ? copyToWeb(editor.layout, keys, source, editor.activityId) : null;
  }

  function copyKeys(from: number | null): void {
    const copy = keyCopy(from);
    if (!copy) return;
    editor.change(copy.result);
    copying = false;
    snackbar.show(t('remote_map.keys_copied', { count: copy.changed.length }));
  }

  function step(redo: boolean): void {
    if (saving) return;
    if (redo) editor.redo();
    else editor.undo();
    announce();
  }

  function onkeydown(event: KeyboardEvent): void {
    if (!(event.ctrlKey || event.metaKey) || event.altKey) return;
    const key = event.key.toLowerCase();
    // Ctrl+Y is Redo on Windows; Cmd+Y is the browser's on a Mac.
    const redoKey = key === 'y' && event.ctrlKey;
    if ((key !== 'z' && !redoKey) || confirmingReplace || copying || router.leavePending) return;
    // The text of the command search is not of the remote: its own undo.
    if ((event.target as Element).matches?.('input[type="search"]')) return;
    event.preventDefault();
    const redo = redoKey || event.shiftKey;
    if (redo ? editor.canRedo : editor.canUndo) step(redo);
  }

  /** The record of an activity that was deleted; never told from a list that is not read. */
  function gone(name: string): boolean {
    const { activities } = control;
    return (
      name.startsWith(recordKey('')) &&
      hub.connection === 'connected' &&
      activities !== null &&
      !activities.some(({ id }) => recordKey(id) === name)
    );
  }

  async function save(replace = false): Promise<void> {
    if (saving) return;
    saving = true;
    try {
      const records: Record<string, RemoteLayout> = Object.fromEntries(
        Object.entries(editor.changed).map(([name, record]) => [name, toStore(record)]),
      );
      if (!(await stored.save(records, gone, replace))) {
        confirmingReplace = true;
        return;
      }
      editor.clear();
      snackbar.show(t('remote_edit.saved'));
      if (!router.leaveHeld) router.back('/remote');
    } catch (error) {
      showFailure(
        snackbar,
        error instanceof LayoutsTooLargeError
          ? t('remote_edit.too_large')
          : t('remote_edit.save_failed', { error: errorMessage(error) }),
      );
    } finally {
      saving = false;
    }
  }
</script>

<svelte:window {onkeydown} />

<div class="editor" style:--bar="{barHeight}px" bind:this={root}>
  <h1 class="unseen" tabindex="-1">{t('remote_edit.title')}</h1>
  <p class="unseen" aria-live="polite">{announced}</p>

  <div class="bar" role="group" aria-label={t('remote_edit.title')} bind:offsetHeight={barHeight}>
    <div class="activity">
      <SelectField
        label={t('terms.activity')}
        disabled={saving}
        bind:value={() => editor.activityId, (id) => editor.show(id)}
        options={(control.activities ?? []).map(({ id, name }) => ({ value: id, label: name }))}
      />
    </div>
    <div class="actions">
      <IconButton
        aria-label={t('remote_edit.undo')}
        title={t('remote_edit.undo')}
        icon={undoGlyph}
        disabled={saving || !editor.canUndo}
        onclick={() => step(false)}
      />
      <IconButton
        aria-label={t('remote_edit.redo')}
        title={t('remote_edit.redo')}
        icon={redoGlyph}
        disabled={saving || !editor.canRedo}
        onclick={() => step(true)}
      />
    </div>
    <div class="actions end">
      <Button variant="text" disabled={saving} onclick={() => router.back('/remote')}>
        {t('actions.cancel')}
      </Button>
      <Button disabled={!editor.dirty} loading={saving} onclick={() => void save()}>
        {t('actions.save')}
      </Button>
    </div>
  </div>

  {#if stored.changedElsewhere}
    <Banner
      tone="warning"
      message={t('remote_edit.changed_elsewhere')}
      action={{ label: t('remote_edit.reload'), busy: saving, onclick: () => editor.clear() }}
    />
  {/if}

  {#if control.activities && !activity}
    <EmptyState message={t('activity_editor.missing')} />
  {:else if stored.loadError}
    <Banner
      tone="error"
      message={t('remote.layout_failed', { error: stored.loadError })}
      action={{ label: t('actions.retry'), onclick: () => stored.load() }}
    />
  {:else}
    <InventoryGate {inventory}>
      {#if !keys || !remote || !maps || !stored.layouts}
        <p class="note" role="status">{t('app.loading')}</p>
      {:else}
        <!-- An edit made while the Hub answers would be left out of what it saves. -->
        <div class="work" class:beside={beside.current} inert={saving}>
          <div class="remote" {@attach drag.keepFinger}>
            {#if !beside.current}<p class="note">{t('remote_edit.help')}</p>{/if}
            <RemoteFrame wide={wide.current} block={remote.block ? block : undefined}>
              {#if !remote.block}{@render blockButton()}{/if}
              <KeyGrid {sections} {key} {heading} {empty} />
              <div class="actions">
                <Button size="small" variant="tonal" onclick={addSection}>
                  {t('remote_edit.add_section')}
                </Button>
                {#if sources.length > 0}
                  <Button size="small" variant="tonal" onclick={() => void openCopy()}>
                    {t('remote_map.copy_from')}
                  </Button>
                {/if}
                <Button size="small" variant="text" onclick={() => editor.reset()}>
                  {t('remote_edit.reset')}
                </Button>
              </div>
            </RemoteFrame>
          </div>
          {#if beside.current}
            <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
            <section
              class="panel"
              aria-labelledby={`${uid}-panel`}
              onkeydown={(event) => {
                if (event.key === 'Escape' && editor.selected) void focusPlace(editor.selected);
              }}
            >
              <h2 id={`${uid}-panel`} tabindex="-1" bind:this={panelTitle}>
                {editor.selected ? nameOf(editor.selected) : t('remote_edit.none_selected')}
              </h2>
              {#if editor.selected}{@render panel()}{:else}
                <p class="note">{t('remote_edit.help')}</p>
              {/if}
            </section>
          {/if}
        </div>
      {/if}
    </InventoryGate>
  {/if}
</div>

{#if !beside.current}
  <Sheet
    open={sheetOpen && editor.selected !== null}
    title={editor.selected ? nameOf(editor.selected) : ''}
    closeLabel={t('actions.close')}
    onclose={() => void focusPlace(editor.selected)}
  >
    {@render panel()}
  </Sheet>
{/if}

{#if copying}
  <CopySlotSheet
    slot={null}
    slots={sources.map(({ slot }) => slot)}
    keysError={mapsError}
    {keyCopy}
    onkeys={copyKeys}
    onclose={() => (copying = false)}
  />
{/if}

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

{#if dragged}
  <div
    class="dragged"
    aria-hidden="true"
    inert
    style:left="{dragged.left}px"
    style:top="{dragged.top}px"
    style:width="{dragged.width}px"
    style:height="{dragged.height}px"
  >
    <KeyFace key={dragged.key} unbound={!dragged.key.binding} />
  </div>
{/if}

{#snippet panel()}
  {#if keys}
    <KeyPanel
      {editor}
      {keys}
      {shown}
      {sender}
      onmoved={announce}
      onremoved={(place) => void focusPlace(place)}
    />
  {/if}
{/snippet}

{#snippet block()}
  {#if remote?.block}
    <VolumeKeys block={remote.block} {key} />
    <Dpad block={remote.block} {key} />
    <BelowKeys keys={remote.below} {key} {empty} />
    {@render blockButton()}
  {/if}
{/snippet}

{#snippet blockButton()}
  {@render pick({ kind: 'block' }, t('remote_edit.block'))}
{/snippet}

{#snippet heading(title: string | null, section: number)}
  {@render pick({ kind: 'section', section }, title ?? t('remote_edit.untitled_section'))}
{/snippet}

{#snippet pick(place: Place, name: string)}
  <button
    type="button"
    class="pick"
    data-place={placeId(place)}
    aria-pressed={samePlace(place, editor.selected)}
    onclick={() => void select(place)}
  >
    {name}<Icon paths={phosphorPaths(editIcon)} size={20} />
  </button>
{/snippet}

{#snippet key(shown: RemoteKey, shape: KeyShape | undefined, place: Place)}
  <KeyFace
    key={shown}
    {shape}
    unbound={!shown.binding}
    data-place={placeId(place)}
    aria-label={keyName(shown)}
    aria-pressed={samePlace(place, editor.selected)}
    data-lifted={place.kind === 'slot' && samePlace(place, drag.dragged?.from ?? null)
      ? ''
      : undefined}
    data-over={place.kind === 'slot' && drag.isOver(place) ? '' : undefined}
    onpointerdown={place.kind === 'slot' ? (event) => drag.press(event, place) : undefined}
    onclick={() => void select(place)}
  />
{/snippet}

{#snippet empty(place: Slot)}
  <button
    type="button"
    class="empty"
    data-place={placeId(place)}
    data-over={drag.isOver(place) ? '' : undefined}
    aria-label={slotName(t('remote_edit.empty_slot'), place)}
    aria-pressed={samePlace(place, editor.selected)}
    onclick={() => void select(place)}
  >
    <Icon paths={phosphorPaths(plusIcon)} size={20} />
  </button>
{/snippet}

{#snippet undoGlyph()}<Icon paths={phosphorPaths(undoIcon)} />{/snippet}
{#snippet redoGlyph()}<Icon paths={phosphorPaths(redoIcon)} />{/snippet}

<style>
  .editor {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .unseen {
    position: absolute;
    width: 1px;
    height: 1px;
    margin: 0;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }

  .bar {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: var(--space-2);
    padding-block: var(--space-2);
    border-bottom: 1px solid var(--divider);
    background: var(--canvas);
  }

  .activity {
    flex: 1 1 16rem;
    max-width: 24rem;
  }

  /* What gets the focus under the bar stops clear of it. */
  .editor :global([data-place]) {
    scroll-margin-top: var(--bar);
  }

  /* On a phone on its side the bar would hide the keys. */
  @media (min-height: 480px) {
    .bar {
      position: sticky;
      top: 0;
      z-index: 2;
    }
  }

  .remote,
  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    min-width: 0;
  }

  .beside {
    display: grid;
    grid-template-columns: minmax(0, 1fr) 20rem;
    align-items: start;
    gap: var(--space-6);
  }

  .panel {
    position: sticky;
    top: calc(var(--bar) + var(--space-2));
    max-height: calc(100dvh - var(--bar) - var(--space-5));
    padding: var(--space-4);
    overflow-y: auto;
    border-radius: var(--radius-card);
    background: var(--card);
  }

  h2 {
    margin: 0;
    font-size: var(--size-sheet-title);
    font-weight: 500;
    overflow-wrap: anywhere;
  }

  h2:focus {
    outline: none;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .end {
    margin-inline-start: auto;
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  /* As high as the title it stands for, so that no key moves; the space around it takes a press. */
  .pick {
    position: relative;
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
    padding: 0;
    margin: 0 0 var(--space-2);
    border: 0;
    border-radius: var(--radius-chip);
    background: none;
    color: var(--primary);
    font: inherit;
    font-size: var(--size-label);
    font-weight: 500;
    line-height: 1.3;
    text-align: start;
    overflow-wrap: anywhere;
    cursor: pointer;
  }

  /* The icon is higher than the line. */
  .pick :global(svg) {
    margin-block: calc(-1 * var(--space-1));
  }

  .pick::before {
    content: '';
    position: absolute;
    inset: calc(-1 * var(--space-4)) calc(-1 * var(--space-2)) calc(-1 * var(--space-2));
  }

  .empty {
    display: grid;
    place-items: center;
    min-width: var(--key-min);
    min-height: var(--key-min);
    padding: 0;
    border: 1px dashed var(--outline);
    border-radius: var(--radius-key);
    background: none;
    color: var(--text-variant);
    cursor: pointer;
  }

  .pick[aria-pressed='true'],
  .empty[aria-pressed='true'] {
    outline: 2px solid var(--primary);
    outline-offset: 1px;
  }

  .remote :global([data-lifted]) {
    opacity: 0.4;
  }

  .remote :global([data-over]) {
    outline: 2px dashed var(--primary);
    outline-offset: 1px;
  }

  .dragged {
    position: fixed;
    z-index: 3;
    display: grid;
    pointer-events: none;
  }

  .pick:focus-visible,
  .empty:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }
</style>
