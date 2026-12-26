import type { CustomIcon } from '../services/icons';

/**
 * The full icon set of the legacy picker (docs/UI_INVENTORY.md 18.03): the Hub's stock icons and
 * the uploaded ones, stored by file name as the legacy UI stores them, so the Hub and the remotes
 * resolve them as before (payload/source/remote/remote_config.c, `resolve_device_icon`).
 */

/** The picker's categories, those of the legacy picker (`renderIconPickerGrid`). */
export const ICON_CATEGORIES = [
  'all',
  'custom',
  'activities',
  'devices',
  'home',
  'commands',
  'settings',
] as const;
export type IconCategory = (typeof ICON_CATEGORIES)[number];

/** A stock icon's name, legacy category and search words, by file name. */
export type StockIcons = Readonly<Record<string, readonly string[]>>;

export interface CatalogIcon {
  /** The stored value: the file name. */
  key: string;
  label: string;
  category: Exclude<IconCategory, 'all'>;
  /** Lower-case name, file name and search words. */
  text: string;
  /** Where the Hub serves the image; none when it does not hold it. */
  image?: string;
}

/**
 * The files of an icon that comes in a set, by the end of the name, and what each adds to its label.
 * `stock-icons.json` names a set once, under its GUID.
 */
const SMALL_VARIANTS = [
  ['', ' (Large)'],
  ['_small', ''],
  ['_smallon', ' (Active)'],
] as const;
const SMART_VARIANTS = [
  ['_off', ' (Inactive)'],
  ['_on', ' (Active)'],
] as const;

/**
 * The stock icons' names, categories and search words (from the legacy UI's
 * `android-app/src/icon-metadata.json`, without the GUID words). Loaded when the picker opens: they
 * are not part of the first load.
 */
export async function loadStockIcons(): Promise<StockIcons> {
  const { files, small, smart } = (await import('./stock-icons.json')).default;
  const icons: Record<string, readonly string[]> = { ...files };
  for (const [sets, variants] of [
    [small, SMALL_VARIANTS],
    [smart, [...SMALL_VARIANTS, ...SMART_VARIANTS]],
  ] as const) {
    for (const [stem, [name, ...rest]] of Object.entries(sets)) {
      for (const [end, state] of variants) icons[`${stem}${end}.png`] = [name + state, ...rest];
    }
  }
  return icons;
}

const DEVICE_FILE =
  /^(tv|receiver|soundbar|speaker|audio|display|monitor|screen|player|console|cable|satellite|streamer|projector|subwoofer|amp|bluray|dvd|shield|xbox|playstation|ps|firetv|roku|apple|sonos|heos|switch)(\.png)?$/;
const DEVICE_NAME =
  /soundbar|speaker|subwoofer|curved display|gaming monitor|receiver|amplifier|projector|streamer|blu-ray|dvd player|television|smart tv|cable box|satellite box/;

/** A stock icon's category, by the legacy rules: equipment shown as devices, keys as commands. */
export function stockCategory(
  file: string,
  name: string,
  legacy = 'other',
): CatalogIcon['category'] {
  const lower = file.toLowerCase();
  if (legacy === 'other' && (lower.startsWith('button_') || /^\d+\.png$/.test(lower))) {
    return 'commands';
  }
  if (
    (legacy === 'other' || legacy === 'activity') &&
    (DEVICE_FILE.test(lower) || DEVICE_NAME.test(name.toLowerCase()))
  ) {
    return 'devices';
  }
  switch (legacy) {
    case 'activity':
      return 'activities';
    case 'device':
      return 'devices';
    case 'home':
    case 'commands':
      return legacy;
    default:
      return 'settings';
  }
}

/** A file name as words: `custom_my-kodi.png` is "My kodi". */
export function iconFileLabel(file: string): string {
  const words = file
    .split('/')
    .pop()!
    .replace(/\.png$/i, '')
    .replace(/^custom_/i, '')
    .replace(/[-_]+/g, ' ')
    .trim();
  return words.charAt(0).toUpperCase() + words.slice(1);
}

const GUID_FILENAME = /[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}/i;

/** True when a file name contains a raw UUID/GUID (e.g. legacy Harmony asset names). */
export function isGuidFilename(file: string): boolean {
  return GUID_FILENAME.test(file);
}

/**
 * Secondary filename caption under an icon tile: never prints raw GUIDs, and shows a readable
 * filename only for uploaded icons or to tell apart tiles that share the same label.
 */
export function iconTileDetail(options: {
  key: string;
  isCustom: boolean;
  duplicateLabel: boolean;
}): string | undefined {
  const { key, isCustom, duplicateLabel } = options;
  if (isGuidFilename(key)) return undefined;
  return isCustom || duplicateLabel ? key : undefined;
}

/** The same icon with or without `.png`, in any case. */
export function iconFileKey(file: string): string {
  return file.toLowerCase().replace(/\.png$/, '');
}

const imageUrl = (baseUrl: string, path: string) => `${baseUrl.replace(/\/+$/, '')}${path}`;

/**
 * Every icon to offer: the uploaded ones first, then the stock ones by name. A stock icon has an
 * image only when the Hub lists it (it holds the archive); the others are drawn by the app.
 */
export function buildCatalog(options: {
  stock: StockIcons;
  /** `GET /api/icons`: the files this Hub serves. */
  hubNames: readonly string[];
  custom: readonly CustomIcon[];
  /** The Hub's origin; empty on the Hub's own page. */
  baseUrl: string;
  /**
   * Changes on each upload or delete: a replaced icon keeps its address, which the Hub serves as
   * `immutable`, so the browser's copy is told from the new one by it.
   */
  revision: number;
}): CatalogIcon[] {
  const { stock, hubNames, custom, baseUrl, revision } = options;
  const customKeys = new Set(custom.map((icon) => iconFileKey(icon.filename)));
  const served = new Set(hubNames.map(iconFileKey));
  const uploaded = custom.map<CatalogIcon>((icon) => {
    const label = iconFileLabel(icon.filename);
    return {
      key: icon.filename,
      label,
      category: 'custom',
      text: `${label} ${icon.filename} custom`.toLowerCase(),
      image: imageUrl(baseUrl, `${icon.url}?v=${revision}`),
    };
  });
  const stockFiles = new Set([...Object.keys(stock), ...hubNames]);
  const stockIcons = [...stockFiles]
    .filter((file) => !customKeys.has(iconFileKey(file)))
    .map<CatalogIcon>((file) => {
      const [name = iconFileLabel(file), category, words = ''] = Object.hasOwn(stock, file)
        ? stock[file]
        : [];
      return {
        key: file,
        label: name,
        category: stockCategory(file, name, category),
        text: `${name} ${file} ${words}`.toLowerCase(),
        ...(served.has(iconFileKey(file)) && {
          image: imageUrl(baseUrl, `/assets/icons/${encodeURIComponent(file)}`),
        }),
      };
    });
  const byLabel = (a: CatalogIcon, b: CatalogIcon) =>
    a.label.localeCompare(b.label, undefined, { sensitivity: 'base' });
  return [...uploaded.sort(byLabel), ...stockIcons.sort(byLabel)];
}

/**
 * How many icons have each label, in lower case. A plain `Map`, as the counts never change once
 * made: a `SvelteMap` makes a signal per label, which slows down the picker's first render.
 */
export function countLabels(icons: readonly CatalogIcon[]): ReadonlyMap<string, number> {
  const counts = new Map<string, number>();
  for (const { label } of icons) {
    const key = label.toLowerCase();
    counts.set(key, (counts.get(key) ?? 0) + 1);
  }
  return counts;
}

/** The icons of a category whose name, file name or search words hold the query. */
export function filterIcons<T extends { category: string; text: string }>(
  icons: readonly T[],
  category: IconCategory,
  query: string,
): T[] {
  const words = query.toLowerCase().trim();
  return icons.filter(
    (icon) =>
      (category === 'all' || icon.category === category) && (!words || icon.text.includes(words)),
  );
}
