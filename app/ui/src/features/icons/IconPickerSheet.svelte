<script lang="ts">
  import { untrack } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import Chip from '../../lib/components/Chip.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import HubImage from '../../lib/components/HubImage.svelte';
  import Progress from '../../lib/components/Progress.svelte';
  import SegmentedTabs, { type SegmentItem } from '../../lib/components/SegmentedTabs.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import {
    analyzeIsDarkSilhouette,
    blobToDataUrl,
    loadImageElement,
    renderIconToPng,
    sanitizeIconName,
    svgTextToDataUrl,
    type IconRenderMode,
    type RenderedIcon,
  } from '../../lib/icons/customIconProcessor';
  import {
    fetchIconAssetBlob,
    listCatalogCountries,
    loadOnlineCatalog,
    searchOnlineIcons,
    type IconSourceId,
    type OnlineIconItem,
  } from '../../lib/icons/onlineCatalog';
  import { appHubHttp, appSession } from '../../lib/services/app-hub';
  import {
    CUSTOM_ICON_MAX_BYTES,
    getCustomIconLimits,
    listCustomIcons,
    uploadCustomIcon,
  } from '../../lib/services/customIcons';
  import type { CustomIconEntry } from '../../lib/services/types';

  interface Props {
    open: boolean;
    /** Target kind when saving (`activity`, `device`, or `custom`). */
    targetType?: 'activity' | 'device' | 'custom';
    /** Optional target id used for `<type>_<id>.png`. */
    targetId?: string;
    /** Called when an icon is picked or saved. */
    onselect: (filename: string, url?: string) => void;
    onclose: () => void;
    /** The tab it opens on; the Online tab reads the catalog at once. */
    tab?: 'hub' | 'upload' | 'online';
  }

  let { open, targetType = 'custom', targetId, onselect, onclose, tab = 'hub' }: Props = $props();

  type TabId = 'hub' | 'upload' | 'online';
  let activeTab = $state<TabId>(untrack(() => tab));

  // Hub tab state
  let hubIcons = $state<CustomIconEntry[]>([]);
  let maxIconBytes = $state(CUSTOM_ICON_MAX_BYTES);
  let loadingHub = $state(false);
  let hubError = $state('');

  // Upload tab state
  let urlInput = $state('');
  let fetchingUrl = $state(false);
  let uploadError = $state('');

  // Online tab state: the catalog is read when the tab is first opened, not before
  let onlineLoaded = false;
  let onlineLoading = $state(false);
  let onlineError = $state('');
  let catalogItems = $state<OnlineIconItem[]>([]);
  let searchQuery = $state('');
  let selectedSource = $state<IconSourceId | 'all'>('all');
  let selectedCountry = $state('');
  let loadingOnlineItemId = $state<string | null>(null);

  // Preview / save state
  let selectedImage = $state<HTMLImageElement | null>(null);
  let selectedTintHex = $state<string | undefined>(undefined);
  let renderMode = $state<IconRenderMode>('original');
  let iconName = $state('');
  let rendered = $state<RenderedIcon | null>(null);
  let saving = $state(false);
  let saveError = $state('');

  const isAdmin = $derived(
    appSession().status === 'open' ||
      (appSession().status === 'signed-in' && appSession().role === 'admin'),
  );

  const tabs = $derived<SegmentItem[]>([
    { id: 'hub', label: t('icons.tab_hub') },
    { id: 'upload', label: t('icons.tab_upload') },
    { id: 'online', label: t('icons.tab_online') },
  ]);

  const modeSegments = $derived<SegmentItem[]>([
    { id: 'brand', label: t('icons.mode_brand'), disabled: !selectedTintHex },
    { id: 'original', label: t('icons.mode_original') },
    { id: 'white', label: t('icons.mode_white') },
  ]);

  const countries = $derived(listCatalogCountries(catalogItems, selectedSource));
  const searchResults = $derived(
    searchOnlineIcons(catalogItems, searchQuery, {
      source: selectedSource,
      country: selectedCountry || undefined,
      limit: 60,
    }),
  );

  $effect(() => {
    if (!open) return;
    void loadHubIcons();
  });

  $effect(() => {
    if (!selectedImage) {
      rendered = null;
      return;
    }
    try {
      rendered = renderIconToPng(selectedImage, {
        mode: renderMode,
        tintHex: selectedTintHex,
        maxBytes: maxIconBytes,
      });
    } catch (error) {
      saveError = error instanceof Error ? error.message : String(error);
      rendered = null;
    }
  });

  async function loadHubIcons(): Promise<void> {
    loadingHub = true;
    hubError = '';
    try {
      const [res, activeLimits] = await Promise.all([
        listCustomIcons(appHubHttp),
        getCustomIconLimits(appHubHttp),
      ]);
      hubIcons = res.icons ?? [];
      maxIconBytes = activeLimits.max_icon_bytes;
    } catch (error) {
      hubError = error instanceof Error ? error.message : String(error);
    } finally {
      loadingHub = false;
    }
  }

  function resetPreview(): void {
    selectedImage = null;
    selectedTintHex = undefined;
    renderMode = 'original';
    iconName = '';
    rendered = null;
    saveError = '';
  }

  async function applyLoadedImage(
    img: HTMLImageElement,
    suggestedName: string,
    options: { hex?: string; preferMode?: IconRenderMode } = {},
  ): Promise<void> {
    saveError = '';
    selectedImage = img;
    selectedTintHex = options.hex;
    iconName = sanitizeIconName(suggestedName, targetType === 'custom' ? 32 : 19);

    if (options.preferMode) {
      renderMode = options.preferMode;
      return;
    }

    // Auto-suggest white silhouette for dark monochrome images.
    try {
      const canvas = document.createElement('canvas');
      canvas.width = 64;
      canvas.height = 64;
      const ctx = canvas.getContext('2d');
      if (ctx) {
        ctx.drawImage(img, 0, 0, 64, 64);
        renderMode = analyzeIsDarkSilhouette(ctx, 64, 64) ? 'white' : 'original';
        return;
      }
    } catch {
      // Ignore canvas readback failures.
    }
    renderMode = 'original';
  }

  async function handleFileChange(event: Event): Promise<void> {
    const input = event.currentTarget as HTMLInputElement;
    const file = input.files?.[0];
    if (!file) return;
    uploadError = '';
    try {
      const dataUrl = await blobToDataUrl(file);
      const img = await loadImageElement(dataUrl);
      await applyLoadedImage(img, file.name);
    } catch (error) {
      uploadError = error instanceof Error ? error.message : String(error);
    } finally {
      input.value = '';
    }
  }

  async function handleFetchUrl(): Promise<void> {
    const url = urlInput.trim();
    if (!url) return;
    fetchingUrl = true;
    uploadError = '';
    try {
      const blob = await fetchIconAssetBlob(url, appHubHttp, { allowProxy: isAdmin });
      const dataUrl = await blobToDataUrl(blob);
      const img = await loadImageElement(dataUrl);
      const label = url.split('/').pop()?.split('?')[0] || 'icon';
      await applyLoadedImage(img, label);
    } catch (error) {
      uploadError =
        error instanceof Error && error.message === 'CORS_BLOCKED_ADMIN_REQUIRED'
          ? t('icons.cors_admin_required')
          : error instanceof Error
            ? error.message
            : String(error);
    } finally {
      fetchingUrl = false;
    }
  }

  async function handleEnableOnline(forceRefresh = false): Promise<void> {
    onlineLoaded = true;
    onlineLoading = true;
    onlineError = '';
    try {
      const result = await loadOnlineCatalog({ forceRefresh });
      catalogItems = result.items;
    } catch (error) {
      onlineError = error instanceof Error ? error.message : String(error);
    } finally {
      onlineLoading = false;
    }
  }

  /** Opens a tab; the Online tab reads the catalog the first time (from the cache when fresh). */
  function openTab(id: TabId): void {
    activeTab = id;
    if (id === 'online' && !onlineLoaded) void handleEnableOnline(false);
  }

  // Opened on the Online tab: read the catalog now.
  $effect(() => {
    if (open && activeTab === 'online' && !onlineLoaded) void handleEnableOnline(false);
  });

  async function handleSelectOnlineItem(item: OnlineIconItem): Promise<void> {
    loadingOnlineItemId = item.id;
    onlineError = '';
    try {
      const blob = await fetchIconAssetBlob(item.url, appHubHttp, { allowProxy: isAdmin });
      let dataUrl: string;
      const isSvg = blob.type.includes('svg') || /\.svg(?:$|\?)/i.test(item.url);
      if (isSvg) {
        const text = await blob.text();
        dataUrl = svgTextToDataUrl(text, item.hex);
      } else {
        dataUrl = await blobToDataUrl(blob);
      }
      const img = await loadImageElement(dataUrl);
      await applyLoadedImage(img, item.id, {
        hex: item.hex,
        // Default simple-icons mode: Brand hex colour.
        preferMode: item.source === 'simple-icons' && item.hex ? 'brand' : undefined,
      });
    } catch (error) {
      onlineError =
        error instanceof Error && error.message === 'CORS_BLOCKED_ADMIN_REQUIRED'
          ? t('icons.cors_admin_required')
          : error instanceof Error
            ? error.message
            : String(error);
    } finally {
      loadingOnlineItemId = null;
    }
  }

  async function handleSave(): Promise<void> {
    if (!rendered) return;
    saving = true;
    saveError = '';
    try {
      const cleanName = sanitizeIconName(iconName, targetType === 'custom' ? 32 : 19);
      const res = await uploadCustomIcon(appHubHttp, {
        type: targetType === 'custom' ? undefined : targetType,
        id: targetType === 'custom' ? undefined : targetId || cleanName,
        name: targetType === 'custom' ? cleanName : undefined,
        image_base64: rendered.dataUrl,
      });
      resetPreview();
      await loadHubIcons();
      onselect(res.filename, res.url);
    } catch (error) {
      const message = error instanceof Error ? error.message : String(error);
      saveError = t('icons.upload_error', { error: message });
    } finally {
      saving = false;
    }
  }

  function formatKb(bytes: number): string {
    return (bytes / 1024).toFixed(1);
  }
</script>

<Sheet {open} title={t('icons.picker_title')} closeLabel={t('actions.close')} {onclose}>
  <div class="picker">
    <SegmentedTabs
      label={t('icons.picker_title')}
      segments={tabs}
      selected={activeTab}
      onselect={(id) => openTab(id as TabId)}
    />

    {#if activeTab === 'hub'}
      {#if loadingHub}
        <Progress label={t('app.loading')} />
      {:else if hubError}
        <Banner
          tone="error"
          message={hubError}
          action={{ label: t('actions.retry'), onclick: loadHubIcons }}
        />
      {:else if hubIcons.length === 0}
        <EmptyState message={t('icons.empty_hub')}>
          {#snippet action()}
            <Button variant="tonal" onclick={() => openTab('online')}>
              {t('icons.online_enable')}
            </Button>
          {/snippet}
        </EmptyState>
      {:else}
        <div class="hub-grid">
          {#each hubIcons as icon (icon.filename)}
            <button
              type="button"
              class="hub-item"
              onclick={() => onselect(icon.filename, icon.url)}
            >
              <HubImage src={icon.url} alt={icon.filename} size={40} />
              <span class="hub-name">{icon.filename}</span>
            </button>
          {/each}
        </div>
      {/if}
    {:else if activeTab === 'upload'}
      <div class="upload-section">
        <label class="file-label">
          <span>{t('icons.upload_file')}</span>
          <input
            type="file"
            accept="image/png,image/svg+xml,image/jpeg,image/webp"
            onchange={handleFileChange}
          />
        </label>

        <div class="url-row">
          <TextField
            label={t('icons.upload_url_label')}
            type="url"
            placeholder={t('icons.upload_url_placeholder')}
            bind:value={urlInput}
          />
          <Button
            variant="tonal"
            loading={fetchingUrl}
            disabled={!urlInput.trim()}
            onclick={handleFetchUrl}
          >
            {t('icons.fetch')}
          </Button>
        </div>

        {#if uploadError}
          <Banner tone="error" message={uploadError} />
        {/if}
      </div>
    {:else if activeTab === 'online'}
      {#if onlineLoading}
        <Progress label={t('icons.online_loading')} />
      {:else}
        <div class="online-controls">
          <TextField
            label={t('icons.search_placeholder')}
            type="search"
            placeholder={t('icons.search_placeholder')}
            bind:value={searchQuery}
          />

          <div class="chip-row" role="group" aria-label={t('icons.source_all')}>
            <Chip
              variant="filter"
              label={t('icons.source_all')}
              selected={selectedSource === 'all'}
              onchange={() => {
                selectedSource = 'all';
                selectedCountry = '';
              }}
            />
            <Chip
              variant="filter"
              label={t('icons.source_brands')}
              selected={selectedSource === 'simple-icons'}
              onchange={() => {
                selectedSource = 'simple-icons';
                selectedCountry = '';
              }}
            />
            <Chip
              variant="filter"
              label={t('icons.source_tv_logos')}
              selected={selectedSource === 'tv-logos'}
              onchange={() => {
                selectedSource = 'tv-logos';
                selectedCountry = '';
              }}
            />
            <Chip
              variant="filter"
              label={t('icons.source_picons')}
              selected={selectedSource === 'picons'}
              onchange={() => {
                selectedSource = 'picons';
                selectedCountry = '';
              }}
            />
          </div>

          {#if countries.length > 0 && (selectedSource === 'tv-logos' || selectedSource === 'picons')}
            <select
              class="country-select"
              aria-label={t('icons.country_all')}
              bind:value={selectedCountry}
            >
              <option value="">{t('icons.country_all')}</option>
              {#each countries as country (country)}
                <option value={country}>{country.toUpperCase()}</option>
              {/each}
            </select>
          {/if}
        </div>

        {#if onlineError}
          <Banner
            tone="error"
            message={t('icons.online_error', { error: onlineError })}
            action={{ label: t('actions.retry'), onclick: () => handleEnableOnline(true) }}
          />
        {/if}

        {#if searchResults.length === 0}
          <EmptyState message={t('icons.online_empty')}>
            {#snippet action()}
              <Button variant="text" onclick={() => (searchQuery = '')}>
                {t('actions.retry')}
              </Button>
            {/snippet}
          </EmptyState>
        {:else}
          <div class="online-list">
            {#each searchResults as item (`${item.source}:${item.id}`)}
              <button
                type="button"
                class="online-item"
                disabled={loadingOnlineItemId === item.id}
                onclick={() => handleSelectOnlineItem(item)}
              >
                <span
                  class="online-badge"
                  style:background={item.hex ? `#${item.hex.replace(/^#/, '')}` : undefined}
                >
                  {item.name.slice(0, 2).toUpperCase()}
                </span>
                <span class="online-meta">
                  <span class="online-name">{item.name}</span>
                  <span class="online-sub">
                    {item.source}{item.country ? ` · ${item.country.toUpperCase()}` : ''}
                  </span>
                </span>
              </button>
            {/each}
          </div>
        {/if}
      {/if}
    {/if}

    {#if rendered}
      <div class="preview-card">
        <div class="preview-swatches">
          <div class="swatch dark">
            <img
              src={rendered.dataUrl}
              alt={iconName}
              width={rendered.width}
              height={rendered.height}
            />
          </div>
          <div class="swatch light">
            <img
              src={rendered.dataUrl}
              alt={iconName}
              width={rendered.width}
              height={rendered.height}
            />
          </div>
        </div>

        <div class="preview-fields">
          <SegmentedTabs
            label={t('icons.name_label')}
            segments={modeSegments}
            selected={renderMode}
            onselect={(id) => (renderMode = id as IconRenderMode)}
          />

          <TextField label={t('icons.name_label')} bind:value={iconName} />

          <p class="size-note">
            {t('icons.preview_size', {
              width: rendered.width,
              height: rendered.height,
              size: formatKb(rendered.approxBytes),
            })}
            {#if rendered.downsized}
              — {t('icons.preview_downsized')}
            {/if}
          </p>

          {#if saveError}
            <Banner tone="error" message={saveError} />
          {/if}

          <div class="preview-actions">
            <Button variant="text" onclick={resetPreview}>{t('actions.cancel')}</Button>
            <Button variant="filled" loading={saving} onclick={handleSave}>
              {t('icons.save_use')}
            </Button>
          </div>
        </div>
      </div>
    {/if}
  </div>
</Sheet>

<style>
  .picker {
    display: flex;
    flex-direction: column;
    gap: 16px;
  }

  .hub-grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(84px, 1fr));
    gap: 8px;
  }

  .hub-item {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 6px;
    padding: 10px 6px;
    border: 1px solid var(--outline);
    border-radius: var(--radius-key);
    background: var(--key);
    color: var(--text);
    cursor: pointer;
  }

  .hub-name {
    max-width: 100%;
    overflow: hidden;
    font-size: 11px;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .upload-section,
  .online-controls {
    display: flex;
    flex-direction: column;
    gap: 12px;
  }

  .file-label {
    display: flex;
    flex-direction: column;
    gap: 6px;
    padding: 12px;
    border: 1px dashed var(--outline);
    border-radius: var(--radius-key);
    color: var(--text);
    cursor: pointer;
  }

  .url-row {
    display: grid;
    grid-template-columns: 1fr auto;
    align-items: end;
    gap: 8px;
  }

  .chip-row {
    display: flex;
    flex-wrap: wrap;
    gap: 8px;
  }

  .country-select {
    min-height: 40px;
    padding: 0 12px;
    border: 1px solid var(--outline);
    border-radius: var(--radius-key);
    background: var(--surface);
    color: var(--text);
  }

  .online-list {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(180px, 1fr));
    gap: 8px;
    max-height: 280px;
    overflow-y: auto;
  }

  .online-item {
    display: flex;
    align-items: center;
    gap: 10px;
    padding: 8px 10px;
    border: 1px solid var(--outline);
    border-radius: var(--radius-key);
    background: var(--key);
    color: var(--text);
    text-align: left;
    cursor: pointer;
  }

  .online-badge {
    display: inline-grid;
    flex: 0 0 auto;
    place-items: center;
    width: 32px;
    height: 32px;
    border-radius: 8px;
    background: var(--primary-container);
    color: #fff;
    font-size: 12px;
    font-weight: 600;
  }

  .online-meta {
    display: flex;
    flex-direction: column;
    min-width: 0;
  }

  .online-name {
    overflow: hidden;
    font-size: 14px;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .online-sub {
    color: var(--text-variant);
    font-size: 11px;
  }

  .preview-card {
    display: flex;
    flex-direction: column;
    gap: 12px;
    padding: 12px;
    border: 1px solid var(--outline);
    border-radius: var(--radius-card, 16px);
    background: var(--surface-container, var(--key));
  }

  .preview-swatches {
    display: flex;
    gap: 12px;
  }

  .swatch {
    display: grid;
    place-items: center;
    width: 76px;
    height: 76px;
    border-radius: var(--radius-key);
    border: 1px solid var(--outline);
  }

  .swatch.dark {
    background: #111827;
  }

  .swatch.light {
    background: #f8fafc;
  }

  .preview-fields {
    display: flex;
    flex-direction: column;
    gap: 10px;
  }

  .size-note {
    margin: 0;
    color: var(--text-variant);
    font-size: 12px;
  }

  .preview-actions {
    display: flex;
    justify-content: flex-end;
    gap: 8px;
  }
</style>
