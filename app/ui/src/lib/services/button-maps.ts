import type { HubHttpClient } from './http';
import type { RemoteSlotMap } from './types';

/**
 * The button maps of the Harmony RF remote slots, 1 to 6 (docs/API.md 7.6). The Homatics B25's
 * map has its own service (`bt-remote.ts`).
 */
type MapHttp = Pick<HubHttpClient, 'get' | 'post'>;

/**
 * The stored map, with the sections a map may leave out. A slot without a map answers
 * `{"ok": true, "mappings": []}`: those two fields are the reply's, not the map's, and would be
 * stored with it on the next save.
 */
export async function getButtonMap(http: MapHttp, slot: number): Promise<RemoteSlotMap> {
  const reply = await http.get<Partial<RemoteSlotMap> | null>(`/api/rf-mapping?slot=${slot}`);
  const map = { ...reply };
  delete map['ok'];
  delete map['mappings'];
  return {
    ...map,
    activities: map.activities ?? {},
    devices: map.devices ?? {},
    layers: map.layers ?? {},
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
