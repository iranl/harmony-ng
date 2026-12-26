<script lang="ts">
  import moreIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
  import Badge from '../../../lib/components/Badge.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Menu, { type MenuItem } from '../../../lib/components/Menu.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { Device, RemoteSlotMap } from '../../../lib/services/types';
  import { moveItem } from '../../../lib/util/list';
  import { commandsOf, deviceById, summarizeBinding, type Names } from './button-map';
  import {
    changeScreenButtons,
    deviceScreenButtons,
    favoritesOption,
    MAX_SCREEN_BUTTONS,
    SLOT_SCREEN_ROOM,
    slotScreenEntries,
    storedScreenButtons,
    widthOf,
    withFavoritesOption,
    withScreenButtons,
    type ScreenButton,
    type ScreenButtonsAt,
  } from './screen-buttons';
  import ScreenButtonSheet from './ScreenButtonSheet.svelte';
  import FavoritesImportSheet from './FavoritesImportSheet.svelte';
  import { importedFavorites } from './favorites-import';
  import type { IconPickerHttp } from '../../../lib/components/IconPicker.svelte';

  /**
   * The on-screen buttons of an activity or a device page, or an activity's favourites grid
   * (docs/UI_INVENTORY.md 11.3.14, 11.3.21): add, edit, move and remove them, and turn the grid
   * on or its labels off. A device page without buttons of its own shows every command of the
   * device; choosing its buttons starts from those. Edits change `map` only; the page saves it.
   */
  interface Props {
    map: RemoteSlotMap;
    at: ScreenButtonsAt;
    devices: readonly Device[];
    names: Names;
    /** The device a new button of the activity starts on. */
    deviceId: string;
    /** Opens the long and double press of a button; null where the page offers none. */
    onmultipress: ((index: number) => void) | null;
    /** Where the icon picker reads the Hub's icons; the app's client by default. */
    iconHttp?: IconPickerHttp;
    /** Whether the selected remote supports icons on device pages. */
    remoteDeviceIcons?: boolean;
  }

  let {
    map = $bindable(),
    at,
    devices,
    names,
    deviceId,
    onmultipress,
    iconHttp,
    remoteDeviceIcons = true,
  }: Props = $props();

  /** The button in the sheet: its place and the button as it was opened; `index` null adds one. */
  let editing = $state<{ index: number | null; opened: ScreenButton } | null>(null);
  let changed = $state(false);
  /** The channel list import of the favourites is open. */
  let importing = $state(false);
  /** After an import: the matched icons it could not add. */
  let importNote = $state<string | null>(null);
  /** The device the import opens on: the activity's number pad device, else the new button's. */
  const importDevice = $derived.by(() => {
    const pad = at.scope === 'favorites' ? map.activities?.[at.activityId]?.['numpadDevice'] : null;
    return typeof pad === 'string' && pad ? pad : deviceId;
  });

  const stored = $derived(storedScreenButtons(map, at));
  const device = $derived(at.scope === 'device' ? deviceById(devices, at.deviceId) : null);
  const buttons = $derived(stored ?? []);
  const limit = $derived(MAX_SCREEN_BUTTONS[at.scope]);
  const commandCount = $derived(commandsOf(device).length);
  // Every activity's buttons and favourites share one push: past its room, the last are left out.
  const slotEntries = $derived(at.scope === 'device' ? 0 : slotScreenEntries(map));
  const TEXTS = {
    activity: {
      label: 'remotes.screen_buttons_section',
      help: 'screen_buttons.help_activity',
      none: 'screen_buttons.none_activity',
      add: 'screen_buttons.add',
    },
    favorites: {
      label: 'remotes.favorites_section',
      help: 'screen_buttons.help_favorites',
      none: 'screen_buttons.none_favorites',
      add: 'screen_buttons.add_favorite',
    },
    device: {
      label: 'remotes.screen_buttons_section',
      help: 'screen_buttons.help_device',
      none: 'screen_buttons.none_device',
      add: 'screen_buttons.add',
    },
  } as const;
  const texts = $derived(TEXTS[at.scope]);
  const morePaths = phosphorPaths(moreIcon);
  const widthLabels = {
    '50': 'screen_buttons.width_half',
    '33': 'screen_buttons.width_third',
  } as const;

  const title = (button: ScreenButton, index: number) =>
    button.label || button.command || `#${index + 1}`;

  function subtitle(button: ScreenButton): string {
    const width = widthOf(button);
    const summary = summarizeBinding(button, names);
    // A device page's buttons are full width, favourites a third.
    return width === '100' || at.scope !== 'activity'
      ? summary
      : `${summary} · ${t(widthLabels[width])}`;
  }

  function menuItems(index: number): MenuItem[] {
    return [
      { id: 'edit', label: t('screen_buttons.edit') },
      { id: 'up', label: t('screen_buttons.move_up'), disabled: index === 0 },
      { id: 'down', label: t('screen_buttons.move_down'), disabled: index === buttons.length - 1 },
      ...(onmultipress ? [{ id: 'multi', label: t('screen_buttons.multi_press') }] : []),
      { id: 'remove', label: t('screen_buttons.remove') },
    ];
  }

  const change = (edit: (list: ScreenButton[]) => ScreenButton[]) =>
    (map = changeScreenButtons(map, at, devices, edit));

  function open(index: number | null): void {
    changed = false;
    editing = { index, opened: index === null ? {} : $state.snapshot(buttons[index]!) };
  }

  function onaction(index: number, action: string): void {
    if (action === 'edit') open(index);
    else if (action === 'up' || action === 'down')
      change((list) => moveItem(list, index, index + (action === 'up' ? -1 : 1)));
    else if (action === 'multi') onmultipress?.(index);
    else change((list) => list.filter((_, i) => i !== index));
  }

  /**
   * Puts the edited button back in its place. The Hub's map may have been read again meanwhile:
   * when that place holds another button now, the sheet says so rather than overwrite it.
   */
  function save(button: ScreenButton): void {
    const { index, opened } = editing!;
    if (index === null) {
      change((list) => [...list, button]);
    } else if (JSON.stringify(buttons[index]) === JSON.stringify(opened)) {
      change((list) => list.map((current, i) => (i === index ? button : current)));
    } else {
      changed = true;
      return;
    }
    editing = null;
  }
</script>

<section class="screen-buttons">
  <SectionLabel label={t(texts.label)} />
  <p class="note">{t(texts.help)}</p>
  {#if at.scope === 'favorites'}
    {@const activityId = at.activityId}
    <SwitchRow
      label={t('screen_buttons.favorites_on')}
      checked={favoritesOption(map, activityId, 'enabled')}
      onchange={(on) => (map = withFavoritesOption(map, activityId, 'enabled', on))}
    />
    <SwitchRow
      label={t('screen_buttons.favorites_icon_only')}
      description={t('screen_buttons.favorites_icon_only_hint')}
      checked={favoritesOption(map, activityId, 'iconOnly')}
      onchange={(on) => (map = withFavoritesOption(map, activityId, 'iconOnly', on))}
    />
  {/if}

  {#if stored === null}
    <p class="note">
      {commandCount > MAX_SCREEN_BUTTONS.device
        ? t('screen_buttons.device_default_capped', {
            max: MAX_SCREEN_BUTTONS.device,
            count: commandCount,
            device: device?.name ?? '',
          })
        : t('screen_buttons.device_default', {
            count: commandCount,
            device: device?.name ?? '',
          })}
    </p>
    <div class="actions">
      <Button
        size="small"
        variant="outlined"
        onclick={() => (map = withScreenButtons(map, at, deviceScreenButtons(device)))}
      >
        {t('screen_buttons.customize')}
      </Button>
    </div>
  {:else}
    {#if buttons.length === 0}
      <p class="note">
        {t(texts.none)}
      </p>
    {:else}
      <ListGroup label={t(texts.label)}>
        {#each buttons as button, index (index)}
          <ListRow
            title={title(button, index)}
            subtitle={subtitle(button)}
            onclick={() => open(index)}
          >
            {#snippet trailing()}
              {#if button.longPress || button.doublePress}
                <Badge label={t('remotes.multi_badge')} />
              {/if}
              <Menu
                label={t('screen_buttons.more', { name: title(button, index) })}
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
        disabled={buttons.length >= limit}
        onclick={() => open(null)}
      >
        {t(texts.add)}
      </Button>
      {#if at.scope === 'favorites'}
        <Button size="small" variant="outlined" onclick={() => (importing = true)}>
          {t('favorites_import.open')}
        </Button>
      {/if}
      {#if at.scope === 'device'}
        <Button
          size="small"
          variant="text"
          onclick={() => (map = withScreenButtons(map, at, null))}
        >
          {t('screen_buttons.use_all')}
        </Button>
      {/if}
    </div>
    {#if importNote}
      <p class="note" role="status">{importNote}</p>
    {/if}
    {#if buttons.length >= limit}
      <p class="note">{t('screen_buttons.limit', { count: limit })}</p>
    {/if}
    {#if slotEntries > SLOT_SCREEN_ROOM}
      <p class="note">
        {t('screen_buttons.slot_full', { room: SLOT_SCREEN_ROOM, count: slotEntries })}
      </p>
    {/if}
  {/if}
</section>

{#if importing}
  <FavoritesImportSheet
    {devices}
    deviceId={importDevice}
    current={buttons.length}
    onimport={(added, replace, missedIcons) => {
      change((list) => importedFavorites(list, added, replace));
      importNote = missedIcons ? t('favorites_import.icons_missed', { count: missedIcons }) : null;
      importing = false;
    }}
    onclose={() => (importing = false)}
  />
{/if}

{#if editing}
  <ScreenButtonSheet
    button={editing.opened}
    isNew={editing.index === null}
    {at}
    {names}
    {deviceId}
    {iconHttp}
    {remoteDeviceIcons}
    error={changed ? t('screen_buttons.changed') : null}
    onmultipress={editing.index !== null && onmultipress
      ? () => {
          const idx = editing!.index!;
          editing = null;
          onmultipress(idx);
        }
      : undefined}
    onsave={save}
    onclose={() => (editing = null)}
  />
{/if}

<style>
  .screen-buttons {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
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
