<script lang="ts">
  import { onDestroy } from 'svelte';
  import { SvelteMap, SvelteSet } from 'svelte/reactivity';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { customIconFile, customIconName } from '../../../lib/icons/custom-icon';
  import {
    listCatalogCountries,
    loadOnlineCatalog,
    type OnlineIconItem,
  } from '../../../lib/icons/onlineCatalog';
  import { appHubHttp, appSession } from '../../../lib/services/app-hub';
  import { saveMacro } from '../../../lib/services/commands';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getCustomIcons, getIconNames, uploadCustomIcon } from '../../../lib/services/icons';
  import type { Device } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { commandsOf, deviceById } from './button-map';
  import {
    channelFavorite,
    channelKeys,
    channelMacro,
    channelMacroName,
    channelSteps,
    buildIconIndex,
    decodeListFile,
    favoritesRoom,
    hasChannelMacro,
    knownIcon,
    matchChannelIcon,
    parseChannelList,
    planChannels,
    replacesOtherMacro,
    type ChannelProblem,
  } from './favorites-import';
  import { catalogIconPng } from './favorites-icons';
  import type { ScreenButton } from './screen-buttons';

  /**
   * Imports an activity's favourites from a channel list (docs/UI_INVENTORY.md 11.3.21): pasted or
   * from a file (CSV, text or M3U). Each channel becomes a sequence of the channel device that
   * sends its digits, saved on the Hub at once, and a favourite bound to it, which the page saves
   * with the map. On request, a channel without an icon of the list gets the online catalog's logo
   * of its name, saved on the Hub as a custom icon: the catalog is downloaded only then. Closing
   * the sheet stops an import between two saves, and nothing reaches the map then.
   */
  interface Props {
    devices: readonly Device[];
    /** The device the list opens on: the activity's number pad device, else its first. */
    deviceId: string;
    /** How many favourites the activity has now. */
    current: number;
    http?: HubHttpClient;
    /** The online catalog's icons; the app downloads (or reads its copy of) the catalog. */
    loadCatalog?: () => Promise<readonly OnlineIconItem[]>;
    /** A catalog icon as the PNG the Hub takes; the app draws it as the icon picker does. */
    iconPng?: (item: OnlineIconItem) => Promise<string>;
    /** `missedIcons`: matched icons that could not be added, the favourites have none. */
    onimport: (favorites: ScreenButton[], replace: boolean, missedIcons: number) => void;
    onclose: () => void;
  }

  let {
    devices,
    deviceId,
    current,
    http = appHubHttp,
    loadCatalog = async () => (await loadOnlineCatalog()).items,
    iconPng,
    onimport,
    onclose,
  }: Props = $props();

  // An admin may fetch a picture through the Hub when its site refuses the page (CORS).
  const isAdmin = $derived.by(() => {
    const session = appSession();
    return (
      session.status === 'open' || (session.status === 'signed-in' && session.role === 'admin')
    );
  });
  const drawIcon = (item: OnlineIconItem) =>
    iconPng ? iconPng(item) : catalogIconPng(item, http, isAdmin);

  let text = $state('');
  let mode = $state<'append' | 'replace'>('append');
  let picked = $state<string | null>(null);
  let sendEnter = $state<boolean | null>(null);
  let busy = $state(false);
  let phase = $state<'sequences' | 'icons'>('sequences');
  let progress = $state<{ done: number; total: number } | null>(null);
  let error = $state<string | null>(null);
  /** The icon match: off until asked for, which downloads the catalog. */
  let matchIcons = $state(false);
  let catalog = $state<readonly OnlineIconItem[] | null>(null);
  let catalogLoading = $state(false);
  let catalogError = $state<string | null>(null);
  let country = $state('');
  /** The Hub's icon files (stock and uploaded): a list's third field names one of them. */
  let hubIcons = $state<readonly string[]>([]);
  /** The sheet was closed: an import going on stops and hands nothing over. */
  let closed = false;

  $effect(() => {
    void Promise.all([
      getIconNames(http).catch(() => []),
      getCustomIcons(http).catch(() => []),
    ]).then(([names, custom]) => {
      hubIcons = [...names, ...custom.map((icon) => icon.filename)];
    });
  });

  function close(): void {
    closed = true;
    onclose();
  }

  // leaving the page (Back) also ends the import, as the sheet's own close does
  onDestroy(() => {
    closed = true;
  });

  /** The Hub's icon of a line, when its third field names one the Hub has. */
  const lineIcon = (line: { icon?: string }) => knownIcon(line.icon, hubIcons);

  /** The devices with every digit command: they can tune a channel. */
  const channelDevices = $derived(
    devices.filter((device) => channelKeys(commandsOf(device)).digits !== null),
  );
  const chosen = $derived(
    picked ??
      String(
        (channelDevices.find((device) => String(device.id) === deviceId) ?? channelDevices[0])
          ?.id ?? '',
      ),
  );
  const commands = $derived(commandsOf(deviceById(devices, chosen)));
  const keys = $derived(channelKeys(commands));
  // Enter goes after the digits when the device has it, unless turned off.
  const enter = $derived(keys.enter !== null && (sendEnter ?? true));
  const replace = $derived(mode === 'replace');
  const planned = $derived(
    planChannels(parseChannelList(text), favoritesRoom(current, replace), enter, commands),
  );
  /** A long list shows its first lines; the summary counts them all. */
  const PREVIEW_MAX = 200;
  const stepsOf = (channel: string) =>
    keys.digits ? channelSteps(channel, keys.digits, enter ? keys.enter : null) : [];
  const ok = $derived(planned.filter((line) => line.problem === null));
  const skipped = $derived(planned.length - ok.length);
  const iconIndex = $derived(buildIconIndex(catalog ?? []));
  const countries = $derived(listCatalogCountries(catalog ?? [], 'tv-logos'));
  /** The catalog icon of each channel to import that the list gives none, by its line. */
  const matches = $derived.by(() => {
    const found = new SvelteMap<number, OnlineIconItem>();
    if (!matchIcons || !catalog) return found;
    for (const line of ok) {
      if (lineIcon(line)) continue;
      const item = matchChannelIcon(iconIndex, line.label, country);
      if (item) found.set(line.line, item);
    }
    return found;
  });

  const PROBLEMS: Record<ChannelProblem, MessageKey> = {
    no_number: 'favorites_import.no_number',
    too_long: 'favorites_import.too_long',
    duplicate: 'favorites_import.duplicate',
    over_limit: 'favorites_import.over_limit',
    name_taken: 'favorites_import.name_taken',
  };

  const problem = $derived(
    channelDevices.length === 0
      ? t('favorites_import.no_device')
      : planned.length > 0 && ok.length === 0
        ? t('favorites_import.nothing')
        : null,
  );

  async function turnMatching(on: boolean): Promise<void> {
    // The switch stays enabled while the catalog loads, so it keeps the focus; a press then only
    // turns the match on or off, the one download goes on.
    matchIcons = on;
    if (!on || catalog || catalogLoading) return;
    catalogLoading = true;
    catalogError = null;
    try {
      catalog = await loadCatalog();
    } catch (failure) {
      catalogError = t('favorites_import.catalog_failed', { error: errorMessage(failure) });
      matchIcons = false;
    } finally {
      catalogLoading = false;
    }
  }

  /**
   * Adds the matched icons as custom icons, one at a time, and resolves to the file of each by
   * line, with how many could not be added. An icon stored under the channel's name already is
   * used again. After a refused upload (the Hub's icon room is full) no more are tried.
   */
  async function addIcons(): Promise<{ files: Map<number, string>; missed: number }> {
    const files = new SvelteMap<number, string>();
    let missed = 0;
    if (matches.size === 0) return { files, missed };
    const stored = new SvelteSet(
      (await getCustomIcons(http).catch(() => [])).map((icon) => icon.filename),
    );
    let refused = false;
    progress = { done: 0, total: matches.size };
    for (const line of ok) {
      if (closed) break;
      const item = matches.get(line.line);
      if (!item) continue;
      // a name with letters outside a-z would turn them all into "_": two channels could share
      // one file, so such a name takes the channel number and the catalog id, with its own such
      // letters as code points: a later import may use the same channel number
      const plain = /^[\x20-\x7e]+$/.test(line.label) ? customIconName(line.label) : '';
      const asciiId = item.id.replace(/[^\x20-\x7e]/gu, (c) => c.codePointAt(0)!.toString(36));
      const name = plain || customIconName(`${line.channel}_${asciiId}`);
      const file = customIconFile(name);
      if (stored.has(file)) {
        files.set(line.line, file);
      } else if (refused) {
        missed++;
      } else {
        try {
          const png = await drawIcon(item);
          try {
            const saved = await uploadCustomIcon(http, name, png);
            files.set(line.line, saved.filename || file);
            stored.add(file);
          } catch {
            refused = true;
            missed++;
          }
        } catch {
          missed++; // the picture could not be read or drawn
        }
      }
      progress = { done: progress.done + 1, total: progress.total };
    }
    return { files, missed };
  }

  async function readFile(event: Event): Promise<void> {
    const file = (event.currentTarget as HTMLInputElement).files?.[0];
    if (file) text = decodeListFile(new Uint8Array(await file.arrayBuffer()));
  }

  async function submit(): Promise<void> {
    if (problem || ok.length === 0 || busy || !keys.digits) return;
    busy = true;
    error = null;
    let sequencesDone = false;
    const digits = keys.digits;
    const enterKey = enter ? keys.enter : null;
    try {
      /** The sequence of each channel by its id: the one there already, or the one saved. */
      const ids = new SvelteMap<string, string>();
      phase = 'sequences';
      progress = { done: 0, total: 0 };
      const todo = [];
      for (const line of ok) {
        const steps = channelSteps(line.channel, digits, enterKey);
        const present = channelMacro(commands, line.channel);
        if (hasChannelMacro(commands, line.channel, steps)) {
          if (present?.id !== undefined) ids.set(line.channel, String(present.id));
        } else {
          todo.push({ line, steps, present });
        }
      }
      progress = { done: 0, total: todo.length };
      // One at a time: each save rewrites the device's file on the Hub.
      for (const { line, steps, present } of todo) {
        if (closed) return;
        const id = await saveMacro(http, chosen, {
          name: channelMacroName(line.channel),
          oldName: present?.name ?? '',
          commandId: present?.id === undefined ? '' : String(present.id),
          commandClass: 'fire_once',
          steps,
        });
        if (id) ids.set(line.channel, id);
        progress = { done: progress.done + 1, total: progress.total };
      }
      sequencesDone = true;
      if (closed) return;
      phase = 'icons';
      const icons = await addIcons();
      if (closed) return;
      onimport(
        ok.map((line) =>
          channelFavorite(
            { ...line, icon: lineIcon(line) ?? icons.files.get(line.line) },
            chosen,
            ids.get(line.channel),
          ),
        ),
        replace,
        icons.missed,
      );
    } catch (failure) {
      error = sequencesDone
        ? errorMessage(failure)
        : t('favorites_import.failed', { done: progress?.done ?? 0, error: errorMessage(failure) });
    } finally {
      busy = false;
    }
  }
</script>

<FormSheet
  open
  title={t('favorites_import.title')}
  closeLabel={t('actions.close')}
  message={t('favorites_import.message')}
  submitLabel={ok.length
    ? t('favorites_import.submit_count', { count: ok.length })
    : t('favorites_import.submit')}
  {busy}
  error={problem ?? error}
  onsubmit={() => void submit()}
  onclose={close}
>
  <TextField
    label={t('favorites_import.list')}
    hint={t('favorites_import.list_hint')}
    rows={8}
    code
    disabled={busy}
    bind:value={text}
  />
  <label class="file">
    <span>{t('favorites_import.file')}</span>
    <input
      type="file"
      accept=".csv,.txt,.tsv,.m3u,.m3u8,text/plain,text/csv"
      disabled={busy}
      onchange={(event) => void readFile(event)}
    />
  </label>
  {#if channelDevices.length > 0}
    <SelectField
      disabled={busy}
      label={t('favorites_import.device')}
      value={chosen}
      options={channelDevices.map((device) => ({ value: String(device.id), label: device.name }))}
      onchange={(value) => (picked = value)}
    />
    {#if keys.enter}
      <SwitchRow
        disabled={busy}
        label={t('favorites_import.enter', { command: keys.enter.name })}
        checked={enter}
        onchange={(on) => (sendEnter = on)}
      />
    {/if}
  {/if}
  <RadioGroup
    label={t('favorites_import.mode')}
    disabled={busy}
    bind:value={mode}
    options={[
      { value: 'append', label: t('favorites_import.append', { count: current }) },
      { value: 'replace', label: t('favorites_import.replace') },
    ]}
  />
  <SwitchRow
    disabled={busy}
    label={t('favorites_import.match_icons')}
    description={t('favorites_import.match_icons_hint')}
    checked={matchIcons}
    onchange={(on) => void turnMatching(on)}
  />
  {#if catalogLoading}
    <p class="note" role="status">{t('favorites_import.catalog_loading')}</p>
  {:else if catalogError}
    <p class="problem" role="alert">{catalogError}</p>
  {:else if matchIcons && catalog}
    <SelectField
      disabled={busy}
      label={t('favorites_import.country')}
      value={country}
      options={[
        { value: '', label: t('favorites_import.country_any') },
        ...countries.map((code) => ({ value: code, label: code.replace(/-/g, ' ') })),
      ]}
      onchange={(value) => (country = value)}
    />
  {/if}
  {#if planned.length > 0}
    {#if matchIcons && catalog}
      <p class="note">
        {t('favorites_import.icons_found', { count: matches.size, total: ok.length })}
      </p>
    {/if}
    <p class="note">
      {t('favorites_import.summary', { count: ok.length, skipped })}
    </p>
    <!-- a tab stop, so the keyboard can scroll it -->
    <!-- svelte-ignore a11y_no_noninteractive_tabindex -->
    <ol class="preview" aria-label={t('favorites_import.preview')} tabindex="0">
      {#each planned.slice(0, PREVIEW_MAX) as line (line.line)}
        <li class:skipped={line.problem !== null}>
          <span class="channel">{line.channel || '—'}</span>
          <span class="label">{line.label}</span>
          {#if line.problem}
            <span class="problem">{t(PROBLEMS[line.problem], { line: line.line })}</span>
          {:else if replacesOtherMacro(commands, line.channel, stepsOf(line.channel))}
            <span class="icon">{t('favorites_import.replaces')}</span>
          {/if}
          {#if !line.problem && matches.get(line.line)}
            <span class="icon">
              {t('favorites_import.icon_match', { name: matches.get(line.line)!.name })}
            </span>
          {/if}
        </li>
      {/each}
    </ol>
    <p class="note">{t('favorites_import.device_page')}</p>
  {/if}
  {#if progress && busy}
    <p class="note" role="status">
      {t(phase === 'icons' ? 'favorites_import.icons_saving' : 'favorites_import.saving', {
        done: progress.done,
        total: progress.total,
      })}
    </p>
  {/if}
</FormSheet>

<style>
  .file {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .preview {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    max-height: 16rem;
    margin: 0;
    padding: 0;
    overflow-y: auto;
    list-style: none;
  }

  .preview li {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
    align-items: baseline;
  }

  .preview .channel {
    min-width: 3.5em;
    font-variant-numeric: tabular-nums;
    font-weight: 600;
  }

  .preview .skipped {
    color: var(--text-variant);
  }

  .problem {
    margin: 0;
    font-size: var(--size-caption);
    color: var(--error);
  }

  .preview .icon {
    font-size: var(--size-caption);
    color: var(--text-variant);
  }

  .preview .problem {
    font-size: var(--size-caption);
    color: var(--error);
  }
</style>
