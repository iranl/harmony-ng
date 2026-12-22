import type { HubHttpClient } from '../services/http';
import { fetchIconViaProxy } from '../services/customIcons';

export type IconSourceId = 'simple-icons' | 'tv-logos' | 'picons';

export interface OnlineIconItem {
  readonly source: IconSourceId;
  readonly id: string;
  readonly name: string;
  readonly url: string;
  readonly hex?: string;
  readonly country?: string;
  readonly aliases?: readonly string[];
}

export interface CatalogSourceMeta {
  readonly count: number;
  readonly indexUrl: string;
  readonly license: string;
  readonly attributionUrl: string;
}

export interface CatalogManifest {
  readonly version: string;
  readonly generatedAt: string;
  readonly sources: Partial<Record<IconSourceId, CatalogSourceMeta>>;
}

export interface CatalogCacheInfo {
  readonly fetchedAt: number;
  readonly version?: string;
  readonly itemCount: number;
}

export interface SearchOnlineIconsOptions {
  readonly source?: IconSourceId | 'all';
  readonly country?: string;
  readonly limit?: number;
}

/** Fixed companion catalog repository endpoint (Harmony-NG/icon-catalog). */
export const ICON_CATALOG_BASE_URL =
  'https://raw.githubusercontent.com/Harmony-NG/icon-catalog/main';

export const ICON_CATALOG_MANIFEST_URL = `${ICON_CATALOG_BASE_URL}/manifest.json`;

/** Soft cache TTL for downloaded catalog indexes: 7 days. */
export const CATALOG_CACHE_TTL_MS = 7 * 24 * 60 * 60 * 1000;

const CACHE_DB_NAME = 'harmony-ng-icon-catalog';
const CACHE_STORE_NAME = 'catalog';
const CACHE_KEY_DATA = 'index_v1';

interface CachedCatalogRecord {
  fetchedAt: number;
  manifest: CatalogManifest;
  items: OnlineIconItem[];
}

function openCacheDb(): Promise<IDBDatabase> {
  return new Promise((resolve, reject) => {
    if (typeof indexedDB === 'undefined') {
      reject(new Error('IndexedDB unavailable'));
      return;
    }
    const req = indexedDB.open(CACHE_DB_NAME, 1);
    req.onupgradeneeded = () => {
      const db = req.result;
      if (!db.objectStoreNames.contains(CACHE_STORE_NAME)) {
        db.createObjectStore(CACHE_STORE_NAME);
      }
    };
    req.onsuccess = () => resolve(req.result);
    req.onerror = () => reject(req.error ?? new Error('Failed to open icon catalog cache'));
  });
}

async function readCacheRecord(): Promise<CachedCatalogRecord | null> {
  try {
    const db = await openCacheDb();
    return await new Promise<CachedCatalogRecord | null>((resolve) => {
      const tx = db.transaction(CACHE_STORE_NAME, 'readonly');
      const req = tx.objectStore(CACHE_STORE_NAME).get(CACHE_KEY_DATA);
      req.onsuccess = () => {
        const value = req.result as CachedCatalogRecord | undefined;
        resolve(value && Array.isArray(value.items) ? value : null);
      };
      req.onerror = () => resolve(null);
    });
  } catch {
    return null;
  }
}

async function writeCacheRecord(record: CachedCatalogRecord): Promise<void> {
  try {
    const db = await openCacheDb();
    await new Promise<void>((resolve) => {
      const tx = db.transaction(CACHE_STORE_NAME, 'readwrite');
      tx.objectStore(CACHE_STORE_NAME).put(record, CACHE_KEY_DATA);
      tx.oncomplete = () => resolve();
      tx.onerror = () => resolve();
    });
  } catch {
    // Non-fatal: catalog search still works in-memory for the session.
  }
}

export async function getCatalogCacheInfo(): Promise<CatalogCacheInfo | null> {
  const record = await readCacheRecord();
  if (!record) return null;
  return {
    fetchedAt: record.fetchedAt,
    version: record.manifest?.version,
    itemCount: record.items.length,
  };
}

export async function clearCatalogCache(): Promise<void> {
  try {
    const db = await openCacheDb();
    await new Promise<void>((resolve) => {
      const tx = db.transaction(CACHE_STORE_NAME, 'readwrite');
      tx.objectStore(CACHE_STORE_NAME).delete(CACHE_KEY_DATA);
      tx.oncomplete = () => resolve();
      tx.onerror = () => resolve();
    });
  } catch {
    // Ignore environments without IndexedDB.
  }
}

function resolveIndexUrl(url: string): string {
  if (/^https?:\/\//i.test(url)) return url;
  const clean = url.replace(/^\/+/, '');
  return `${ICON_CATALOG_BASE_URL}/${clean}`;
}

function normalizeSourceItems(source: IconSourceId, raw: unknown): OnlineIconItem[] {
  if (!Array.isArray(raw)) return [];
  const items: OnlineIconItem[] = [];
  for (const entry of raw) {
    if (!entry || typeof entry !== 'object') continue;
    const obj = entry as Record<string, unknown>;
    const id = typeof obj.id === 'string' ? obj.id : typeof obj.slug === 'string' ? obj.slug : '';
    const name =
      typeof obj.name === 'string' ? obj.name : typeof obj.title === 'string' ? obj.title : id;
    const url = typeof obj.url === 'string' ? resolveIndexUrl(obj.url) : '';
    if (!id || !name || !url) continue;
    items.push({
      source,
      id,
      name,
      url,
      hex: typeof obj.hex === 'string' ? obj.hex : undefined,
      country: typeof obj.country === 'string' ? obj.country : undefined,
      aliases: Array.isArray(obj.aliases)
        ? obj.aliases.filter((a): a is string => typeof a === 'string')
        : undefined,
    });
  }
  return items;
}

/**
 * Loads the Harmony-NG icon catalog. Never called automatically on app boot:
 * only invoke after the user explicitly opts into online icon search.
 */
export async function loadOnlineCatalog(
  options: { forceRefresh?: boolean; signal?: AbortSignal; fetchImpl?: typeof fetch } = {},
): Promise<{ manifest: CatalogManifest; items: OnlineIconItem[]; fromCache: boolean }> {
  if (!options.forceRefresh) {
    const cached = await readCacheRecord();
    if (cached && Date.now() - cached.fetchedAt < CATALOG_CACHE_TTL_MS) {
      return { manifest: cached.manifest, items: cached.items, fromCache: true };
    }
  }

  const doFetch = options.fetchImpl ?? globalThis.fetch;
  const manifestRes = await doFetch(ICON_CATALOG_MANIFEST_URL, { signal: options.signal });
  if (!manifestRes.ok) {
    throw new Error(`Catalog manifest request failed (HTTP ${manifestRes.status})`);
  }
  const manifest = (await manifestRes.json()) as CatalogManifest;
  const sources: IconSourceId[] = ['simple-icons', 'tv-logos', 'picons'];
  const allItems: OnlineIconItem[] = [];

  for (const source of sources) {
    const meta = manifest.sources?.[source];
    if (!meta?.indexUrl) continue;
    const res = await doFetch(resolveIndexUrl(meta.indexUrl), { signal: options.signal });
    if (!res.ok) continue;
    const json: unknown = await res.json();
    allItems.push(...normalizeSourceItems(source, json));
  }

  await writeCacheRecord({
    fetchedAt: Date.now(),
    manifest,
    items: allItems,
  });

  return { manifest, items: allItems, fromCache: false };
}

/** Extracts sorted unique country codes from the loaded catalog items. */
export function listCatalogCountries(
  items: readonly OnlineIconItem[],
  source: IconSourceId | 'all' = 'all',
): string[] {
  const set = new Set<string>();
  for (const item of items) {
    if (source !== 'all' && item.source !== source) continue;
    if (item.country) set.add(item.country);
  }
  return Array.from(set).sort((a, b) => a.localeCompare(b));
}

/** Fast client-side ranked search across loaded catalog entries. */
export function searchOnlineIcons(
  items: readonly OnlineIconItem[],
  query: string,
  options: SearchOnlineIconsOptions = {},
): OnlineIconItem[] {
  const source = options.source ?? 'all';
  const country = options.country?.trim() || '';
  const limit = options.limit ?? 60;
  const needle = query.trim().toLowerCase();

  const matches: Array<{ item: OnlineIconItem; score: number }> = [];
  for (const item of items) {
    if (source !== 'all' && item.source !== source) continue;
    if (country && item.country !== country) continue;

    if (!needle) {
      matches.push({ item, score: 0 });
      if (matches.length >= limit) break;
      continue;
    }

    const nameLower = item.name.toLowerCase();
    const idLower = item.id.toLowerCase();
    let score = -1;

    if (nameLower === needle || idLower === needle) score = 0;
    else if (nameLower.startsWith(needle)) score = 1;
    else if (idLower.startsWith(needle)) score = 2;
    else if (nameLower.includes(needle)) score = 3;
    else if (idLower.includes(needle)) score = 4;
    else if (item.aliases?.some((a) => a.toLowerCase().includes(needle))) score = 5;

    if (score !== -1) {
      matches.push({ item, score });
    }
  }

  if (needle) {
    matches.sort((a, b) => a.score - b.score || a.item.name.localeCompare(b.item.name));
  }

  return matches.slice(0, limit).map((m) => m.item);
}

/**
 * Fetches an external icon asset via direct browser CORS first, falling back to the
 * Hub's admin-only `/api/custom-icons/proxy-fetch` endpoint when permitted.
 */
export async function fetchIconAssetBlob(
  url: string,
  http: HubHttpClient,
  options: { allowProxy?: boolean; signal?: AbortSignal; fetchImpl?: typeof fetch } = {},
): Promise<Blob> {
  if (!/^https?:\/\//i.test(url)) {
    throw new Error('Only http:// and https:// URLs are supported');
  }

  const doFetch = options.fetchImpl ?? globalThis.fetch;
  try {
    const res = await doFetch(url, { mode: 'cors', signal: options.signal });
    if (res.ok) return await res.blob();
  } catch (error) {
    if (options.signal?.aborted) throw error;
    // CORS or network error — fall back to Hub proxy if allowed.
  }

  if (!options.allowProxy) {
    throw new Error('CORS_BLOCKED_ADMIN_REQUIRED');
  }

  return fetchIconViaProxy(http, url, options.signal);
}
