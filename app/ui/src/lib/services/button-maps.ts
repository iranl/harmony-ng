import type { HubHttpClient } from './http';
import type { RemoteSlotMap } from './types';

/**
 * The button maps of the Harmony RF remote slots, 1 to 6 (docs/API.md 7.6). The Homatics B25's
 * map has its own service (`bt-remote.ts`).
 */
type MapHttp = Pick<HubHttpClient, 'get' | 'post'>;

/** Top-level sections of a map that are no activity (rf_button_list.c, is_map_section()). */
const MAP_SECTIONS = new Set(['devices', 'layers', 'remote']);

const isObject = (value: unknown): value is Record<string, unknown> =>
  value !== null && typeof value === 'object' && !Array.isArray(value);

/**
 * The stored map, with the sections a map may leave out. A slot without a map answers
 * `{"ok": true, "mappings": []}`: those two fields are the reply's, not the map's, and would be
 * stored with it on the next save. A map of the older layout, with no `activities` object, keeps
 * its activities at the top level, where the Hub reads them only while there is none
 * (rf_keymap.c): they are moved into `activities`, unchanged, so a save does not hide them. A map
 * with an `activities` object, even an empty one, is the Hub's as it is.
 */
export async function getButtonMap(http: MapHttp, slot: number): Promise<RemoteSlotMap> {
  const reply = await http.get<Partial<RemoteSlotMap> | null>(`/api/rf-mapping?slot=${slot}`);
  const map: Record<string, unknown> = { ...reply };
  delete map['ok'];
  delete map['mappings'];
  let activities = map['activities'] as RemoteSlotMap['activities'] | undefined;
  if (activities === undefined) {
    const older = Object.entries(map).filter(
      ([key, value]) => !MAP_SECTIONS.has(key) && isObject(value),
    );
    for (const [key] of older) delete map[key];
    activities = Object.fromEntries(older) as RemoteSlotMap['activities'];
  }
  return {
    ...map,
    activities,
    devices: (map['devices'] as RemoteSlotMap['devices']) ?? {},
    layers: (map['layers'] as RemoteSlotMap['layers']) ?? {},
  };
}

/** Replaces the whole stored map (at most 256 KB). */
export function saveButtonMap(http: MapHttp, slot: number, map: RemoteSlotMap): Promise<unknown> {
  return http.post(`/api/rf-mapping-save?slot=${slot}`, map);
}

export interface SlotCopy {
  copyMappings: boolean;
  /** The remote settings; the Hub copies none to a slot without a screen. */
  copySettings: boolean;
  targetHasScreen: boolean;
}

/** `copiedSettings` is false when the source slot has no stored settings. */
export interface SlotCopyReply {
  ok?: boolean;
  copiedMappings?: boolean;
  copiedSettings?: boolean;
}

/**
 * Copies one slot's mappings, settings or both to another, on the Hub: the target's stored map is
 * replaced, without what only a screen remote uses when the target has none.
 */
export function copySlot(
  http: MapHttp,
  from: number,
  to: number,
  copy: SlotCopy,
): Promise<SlotCopyReply> {
  return http.post<SlotCopyReply>(`/api/rf-mapping-copy?from=${from}&to=${to}`, copy);
}
