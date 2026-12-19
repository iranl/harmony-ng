<script lang="ts" module>
  import type { HubHttpClient } from '../services/http';

  /** What the picker reads and writes on the Hub: the icon lists, the images, the uploads. */
  export type IconPickerHttp = Pick<
    HubHttpClient,
    'baseUrl' | 'get' | 'getBlob' | 'post' | 'request'
  >;

  /**
   * Starts at the page load, so a copy from an earlier visit is not reused, and moves on with each
   * upload or delete: the uploaded icons' addresses then change (icon-catalog.ts).
   */
  let revision = Date.now();
</script>

<script lang="ts">
  import { onMount } from 'svelte';
  import { SvelteMap } from 'svelte/reactivity';
  import { t, type MessageKey } from '../i18n/index.svelte';
  import {
    buildCatalog,
    filterIcons,
    ICON_CATEGORIES,
    iconFileKey,
    iconTileDetail,
    loadStockIcons,
    stockCategory,
    type CatalogIcon,
    type IconCategory,
    type StockIcons,
  } from '../icons/icon-catalog';
  import { appHubHttp } from '../services/app-hub';
  import {
    deleteCustomIcon,
    getCustomIcons,
    getIconNames,
    type CustomIcon,
  } from '../services/icons';
  import { errorMessage } from '../util/errors';
  import Banner from './Banner.svelte';
  import Button from './Button.svelte';
  import Chip from './Chip.svelte';
  import CustomIconForm from './CustomIconForm.svelte';
  import Dialog from './Dialog.svelte';
  import Disclosure from './Disclosure.svelte';
  import IconChoiceGrid, { type IconChoice } from './IconChoiceGrid.svelte';
  import TextField from './TextField.svelte';
  import { appSnackbar, showFailure, type SnackbarService } from './snackbar.svelte.js';

  /**
   * The full icon picker (docs/UI_INVENTORY.md 18.03 and 18.04): the app's own icons first, then
   * every icon of the Hub and of the stock set, by category and by search, shown in batches, and
   * the custom icons, which can be added and deleted here. The stock set and the Hub's lists are
   * read when the picker opens, never in the first load.
   */
  interface Props {
    /** Accessible name of the icons. */
    label: string;
    /** The app's own icons, drawn as the app draws them: shown first. */
    choices: readonly IconChoice[];
    /** The category they are listed in. */
    choicesCategory: Exclude<IconCategory, 'all' | 'custom'>;
    /** The stored icon. */
    value: string;
    onchange: (key: string) => void;
    /** How the app draws an item with this stored icon, for icons the Hub has no image of. */
    draw: (key: string) => readonly string[];
    http?: IconPickerHttp;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    label,
    choices,
    choicesCategory,
    value,
    onchange,
    draw,
    http = appHubHttp,
    snackbar = appSnackbar(),
  }: Props = $props();

  /** Tiles drawn at a time; the next batch comes when the last tile shows. */
  const BATCH = 48;

  interface Entry {
    choice: IconChoice;
    category: CatalogIcon['category'];
    text: string;
  }

  let catalog = $state.raw<CatalogIcon[]>([]);
  let stockData = $state.raw<StockIcons>({});
  let showRemoteOnly = $state(false);
  /** The Hub's lists as last read; `custom` stays `null` until the uploaded icons are read. */
  let hubNames = $state.raw<string[]>([]);
  let custom = $state.raw<CustomIcon[] | null>(null);
  let failed = $state('');
  let query = $state('');
  let category = $state<IconCategory>('all');
  let shown = $state(BATCH);
  let deleting = $state.raw<IconChoice | null>(null);
  let reads = 0;

  const servedKeys = $derived(new Set(hubNames.map(iconFileKey)));
  const ownKeys = $derived(new Set(choices.map((choice) => iconFileKey(choice.key))));
  const hasUnservedStock = $derived(
    Object.keys(stockData).some(
      (file) => !ownKeys.has(iconFileKey(file)) && !servedKeys.has(iconFileKey(file)),
    ),
  );
  const labelCounts = $derived.by(() => {
    const counts = new SvelteMap<string, number>();
    for (const icon of catalog) {
      const k = icon.label.toLowerCase();
      counts.set(k, (counts.get(k) ?? 0) + 1);
    }
    return counts;
  });

  const own = $derived(
    choices.map<Entry>((choice) => ({
      choice,
      category: choicesCategory,
      text: `${choice.label} ${choice.key}`.toLowerCase(),
    })),
  );
  const entries = $derived([
    ...own,
    ...catalog
      .filter((icon) => !ownKeys.has(iconFileKey(icon.key)))
      .map<Entry>((icon) => ({
        choice: {
          key: icon.key,
          label: icon.label,
          detail: iconTileDetail({
            key: icon.key,
            isCustom: icon.category === 'custom',
            duplicateLabel: (labelCounts.get(icon.label.toLowerCase()) ?? 0) > 1,
          }),
          paths: draw(icon.key),
          image: icon.image,
          deletable: icon.category === 'custom',
        },
        category: icon.category,
        text: icon.text,
      })),
  ]);
  /** The stored icon's tile: the same file with or without `.png`, else a tile of its own. */
  const selected = $derived(
    entries.find((entry) => entry.choice.key === value) ??
      entries.find((entry) => iconFileKey(entry.choice.key) === iconFileKey(value)),
  );
  const current = $derived.by<Entry | null>(() => {
    if (!value || selected) return null;
    const stockMatch = Object.entries(stockData).find(
      ([file]) => file === value || iconFileKey(file) === iconFileKey(value),
    );
    return {
      choice: {
        key: value,
        label: stockMatch ? stockMatch[1][0] : t('activity_icons.current'),
        paths: draw(value),
      },
      category: stockMatch
        ? stockCategory(stockMatch[0], stockMatch[1][0], stockMatch[1][1])
        : choicesCategory,
      text: `${stockMatch?.[1][0] ?? ''} ${value}`.toLowerCase(),
    };
  });
  /** The stored icon's tile comes first, so the icon set shows without scrolling. */
  const pinned = $derived(current ?? selected);
  const matches = $derived(
    filterIcons(
      pinned ? [pinned, ...entries.filter((entry) => entry !== pinned)] : entries,
      category,
      query,
    ),
  );
  const visible = $derived(matches.slice(0, shown).map((entry) => entry.choice));

  // A new search or category starts again with one batch.
  $effect(() => {
    void [query, category];
    shown = BATCH;
  });

  /**
   * Reads the stock set and the Hub's two lists, each on its own. A list the Hub cannot give
   * keeps the one read before (none at first), and the stock icons are still offered (drawn by
   * the app).
   */
  async function load(): Promise<void> {
    const run = ++reads;
    failed = '';
    try {
      const hub = Promise.allSettled([getIconNames(http), getCustomIcons(http)]);
      const [stock, [names, uploaded]] = await Promise.all([loadStockIcons(), hub]);
      if (run !== reads) return;
      if (names.status === 'fulfilled') hubNames = names.value;
      if (uploaded.status === 'fulfilled') custom = uploaded.value;
      const error = [names, uploaded].find((read) => read.status === 'rejected');
      if (error) failed = errorMessage(error.reason);
      stockData = stock;
      catalog = buildCatalog({
        stock,
        hubNames,
        custom: custom ?? [],
        baseUrl: http.baseUrl,
        revision,
        includeUnserved: showRemoteOnly || (hubNames.length === 0 && Boolean(failed)),
      });
    } catch (error) {
      // The stock set is a file of the app: a page offline after an update cannot load it.
      if (run === reads) failed = errorMessage(error);
    }
  }

  function toggleRemoteOnly(): void {
    showRemoteOnly = !showRemoteOnly;
    catalog = buildCatalog({
      stock: stockData,
      hubNames,
      custom: custom ?? [],
      baseUrl: http.baseUrl,
      revision,
      includeUnserved: showRemoteOnly || (hubNames.length === 0 && Boolean(failed)),
    });
  }

  onMount(load);

  function uploadedIcon(filename: string): void {
    revision++;
    void load();
    onchange(filename);
  }

  async function remove(choice: IconChoice): Promise<void> {
    deleting = null;
    try {
      await deleteCustomIcon(http, choice.key);
      revision++;
      snackbar.show(t('icon_picker.deleted', { name: choice.label }));
    } catch (error) {
      showFailure(
        snackbar,
        t('icon_picker.delete_failed', { name: choice.label, error: errorMessage(error) }),
      );
    }
    await load();
  }

  /** Shows the next batch once the "more" button scrolls into view. */
  function nextBatchWhenSeen(button: HTMLElement) {
    if (typeof IntersectionObserver === 'undefined') return;
    const observer = new IntersectionObserver((seen) => {
      if (seen.some((entry) => entry.isIntersecting)) shown += BATCH;
    });
    observer.observe(button);
    return () => observer.disconnect();
  }

  const categoryLabel = (each: IconCategory) => t(`icon_picker.category_${each}` as MessageKey);
</script>

<div class="picker">
  <TextField label={t('icon_picker.search')} type="search" autocomplete="off" bind:value={query} />
  <div class="categories" role="group" aria-label={t('icon_picker.categories')}>
    {#each ICON_CATEGORIES as each (each)}
      <!-- One category at a time: a press on the chosen one keeps it. -->
      <Chip
        variant="filter"
        label={categoryLabel(each)}
        bind:selected={
          () => category === each,
          (on) => {
            if (on) category = each;
          }
        }
      />
    {/each}
  </div>

  {#if failed}
    <Banner
      tone="warning"
      message={t('icon_picker.load_failed', { error: failed })}
      action={{ label: t('actions.retry'), onclick: load }}
    />
  {/if}

  <Disclosure title={t('icon_picker.custom_title')}>
    <CustomIconForm
      {http}
      uploaded={custom && custom.map((icon) => icon.filename)}
      onuploaded={uploadedIcon}
    />
  </Disclosure>

  <p class="count" aria-live="polite">{t('icon_picker.count', { count: matches.length })}</p>
  {#if matches.length === 0}
    <p class="none">{t('icon_picker.none')}</p>
  {:else}
    <IconChoiceGrid
      {label}
      choices={visible}
      value={(current ?? selected)?.choice.key ?? ''}
      {onchange}
      ondelete={(choice) => (deleting = choice)}
      deleteLabel={(choice) => t('icon_picker.delete', { name: choice.label })}
    />
  {/if}
  {#if matches.length > shown}
    <div class="more">
      <!-- Keyed by the count shown, so each batch observes the button afresh. -->
      {#key shown}
        <span {@attach nextBatchWhenSeen}></span>
      {/key}
      <Button variant="text" onclick={() => (shown += BATCH)}>{t('icon_picker.more')}</Button>
    </div>
  {/if}
  {#if hasUnservedStock && !(hubNames.length === 0 && failed)}
    <div class="more">
      <Button variant="text" onclick={toggleRemoteOnly}>
        {t(showRemoteOnly ? 'icon_picker.hide_remote_only' : 'icon_picker.show_remote_only')}
      </Button>
    </div>
  {/if}
</div>

<Dialog
  open={deleting !== null}
  title={t('icon_picker.delete_title', { name: deleting?.label ?? '' })}
  message={t('icon_picker.delete_message')}
  destructive
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => deleting && remove(deleting)}
  oncancel={() => (deleting = null)}
/>

<style>
  .picker {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .categories {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .count,
  .none {
    margin: 0;
    font-size: var(--size-label);
    color: var(--text-variant);
  }

  .more {
    display: flex;
    justify-content: center;
  }
</style>
