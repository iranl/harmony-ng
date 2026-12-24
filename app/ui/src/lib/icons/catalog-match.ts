import { ICON_KEYWORDS, iconKeyword, type IconKeyword } from './item-icons';
import type { OnlineIconItem } from './onlineCatalog';

/**
 * Pictures from the online icon catalog (Harmony-NG/icon-catalog) for devices and activities that
 * have none of their own (issue #1115). The app draws a brand keyword such as `xbox` with a generic
 * console; the remotes' themes draw its logo. The match finds the catalog's image, which the app
 * uploads to the Hub as the item's own icon: the Hub serves it to the app and pushes it to the
 * remotes, so both show the same picture.
 */

/** What the catalog calls a brand keyword's maker or service. */
const BRAND_QUERIES: Partial<Readonly<Record<IconKeyword, readonly string[]>>> = {
  ps: ['playstation'],
  xbox: ['xbox'],
  switch: ['nintendo switch', 'nintendo'],
  shield: ['nvidia'],
  apple: ['apple tv', 'apple'],
  roku: ['roku'],
  firetv: ['amazon fire tv', 'fire tv', 'amazon'],
  sonos: ['sonos'],
  netflix: ['netflix'],
};

/**
 * Everyday words that are also some brand's, app's or channel's name ("Satellite", "Music", "Home"):
 * alone they say what an item is or where it stands, not whose it is, so they are not searched.
 */
const NOT_BRANDS: ReadonlySet<string> = new Set(
  'air amp box garage hifi home living matrix movies music play satellite smart video'.split(' '),
);

/** An item the match looks at: a device or an activity. */
export interface MatchItem {
  name: string;
  icon?: string;
  /** A device's maker, the likeliest brand. */
  manufacturer?: string;
}

/**
 * Whether the item's stored icon is a picture of its own: an uploaded file, or a stock image the
 * Hub keeps. A keyword (`xbox.png`, `generic.png`) or nothing is not: the item gets a match.
 */
export function hasOwnPicture(icon: string | undefined): boolean {
  if (!icon) return false;
  const base = icon.split('/').pop()!.toLowerCase();
  if (!base.endsWith('.png')) return false;
  const stem = base.replace(/\.png$/, '').replace(/_(small|smallon|on)$/, '');
  // A keyword's file name (what the legacy editors stored for a keyword) is drawn, not stored.
  return !KEYWORD_NAMES.has(stem);
}

const KEYWORD_NAMES: ReadonlySet<string> = new Set([...ICON_KEYWORDS, 'generic', 'default']);

/**
 * The searches for an item, best first: its brand keyword's names, its maker, its name, then the
 * name's first word ("Samsung" of "Samsung TV").
 */
export function catalogQueries(item: MatchItem): string[] {
  const keyword = (item.icon ? iconKeyword(item.icon) : null) ?? iconKeyword(item.name);
  const queries = [
    ...(keyword ? (BRAND_QUERIES[keyword] ?? []) : []),
    item.manufacturer ?? '',
    item.name,
    item.name.trim().split(/\s+/)[0] ?? '',
  ];
  return [...new Set(queries.map((query) => query.trim().toLowerCase()))].filter(
    (query) => query && !NOT_BRANDS.has(plain(query)),
  );
}

/** Brands first: a channel logo of the same name is the less likely picture of a device. */
const SOURCE_ORDER: Readonly<Record<OnlineIconItem['source'], number>> = {
  extra: 0,
  'simple-icons': 1,
  'home-assistant': 2,
  'dashboard-icons': 3,
  'tv-logos': 4,
  picons: 5,
};

/**
 * The catalog image for an item, or null. Only an exact hit counts: an entry's name, id or alias
 * is the search, but for case, spaces and marks ("Nintendo Switch" is `nintendoswitch`), so a
 * picture the user did not mean is rare.
 */
export function catalogMatch(
  item: MatchItem,
  catalog: readonly OnlineIconItem[],
): OnlineIconItem | null {
  if (hasOwnPicture(item.icon)) return null;
  const index = indexOf(catalog);
  for (const query of catalogQueries(item).map(plain)) {
    const best = index.get(query);
    if (best) return best;
  }
  return null;
}

const indexes = new WeakMap<readonly OnlineIconItem[], Map<string, OnlineIconItem>>();

/** Each plain name to its best entry, made once per catalog read. */
function indexOf(catalog: readonly OnlineIconItem[]): Map<string, OnlineIconItem> {
  let index = indexes.get(catalog);
  if (index) return index;
  index = new Map();
  for (const entry of catalog) {
    for (const name of names(entry)) {
      const known = index.get(name);
      if (!known || SOURCE_ORDER[entry.source] < SOURCE_ORDER[known.source]) index.set(name, entry);
    }
  }
  indexes.set(catalog, index);
  return index;
}

/** Lower case letters and digits only. */
function plain(text: string): string {
  return text
    .normalize('NFKD')
    .toLowerCase()
    .replace(/[^a-z0-9]/g, '');
}

/** An entry's names to compare: its name, the last part of its id, and its aliases. */
function names(entry: OnlineIconItem): string[] {
  const id = entry.id.split('/').pop() ?? entry.id;
  return [entry.name, id, ...(entry.aliases ?? [])].map(plain).filter(Boolean);
}
