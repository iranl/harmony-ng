import type { HubHttpClient } from './http';
import type { RemoteSlotMap } from './types';

/**
 * The button maps: one per RF remote slot (docs/API.md 7.6) and one for the Homatics B25
 * Bluetooth remote (6.7), whose slot the app names `b25`.
 */
type MapHttp = Pick<HubHttpClient, 'get' | 'post'>;

export const isBluetoothSlot = (slot: string): boolean => /^(b25|ble)$/i.test(slot);

const slotQuery = (slot: string) => `?slot=${encodeURIComponent(slot)}`;

/** The stored map, with the three sections a map may leave out. */
export async function getButtonMap(http: MapHttp, slot: string): Promise<RemoteSlotMap> {
  const map = await http.get<Partial<RemoteSlotMap> | null>(
    isBluetoothSlot(slot) ? '/api/remote-mapping' : `/api/rf-mapping${slotQuery(slot)}`,
  );
  return {
    ...map,
    activities: map?.activities ?? {},
    devices: map?.devices ?? {},
    layers: map?.layers ?? {},
  };
}

/** Replaces the whole stored map (at most 256 KB). */
export function saveButtonMap(http: MapHttp, slot: string, map: RemoteSlotMap): Promise<unknown> {
  return http.post(
    isBluetoothSlot(slot) ? '/api/remote-mapping-save' : `/api/rf-mapping-save${slotQuery(slot)}`,
    map,
  );
}
