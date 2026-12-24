import type { HubHttpClient } from './http';
import type { Device } from './types';

/**
 * `POST /api/devices/combine` (docs/API.md 3.11): devices made into one new Combined device; the
 * Hub moves every activity step, remote key, favorite and layout to it and deletes the old ones,
 * all in one go. A preview answers the same and changes nothing.
 */
export interface CombineRename {
  deviceId: string;
  from: string;
  to: string;
}

export interface CombineResult {
  ok: boolean;
  preview?: boolean;
  id: string;
  device: {
    id: string;
    name: string;
    transports?: string[];
    commands?: Array<{ id?: string; name: string; transport?: string }>;
  };
  renamed: CombineRename[];
  /** The inputs that got another name (one of that name came from another device). */
  inputs?: CombineRename[];
  /** Start steps added where an activity picked inputs on two of the devices. */
  inputSteps?: number;
  /** Activities whose own power step for one device gets the power steps of the others. */
  powerSteps?: number;
  /** How many activities and other devices change. */
  activities: number;
  devices: number;
  /** The remote maps and layouts that change. */
  maps: Array<{ file: string; changes: number }>;
}

/** The Hub takes 2 to 8 devices, and a name of up to 63 bytes. */
export const COMBINE_MIN = 2;
export const COMBINE_MAX = 8;
export const COMBINE_NAME_MAX = 63;

export function combineDevices(
  http: Pick<HubHttpClient, 'post'>,
  sources: readonly string[],
  name: string,
  preview: boolean,
): Promise<CombineResult> {
  return http.post<CombineResult>(
    '/api/devices/combine',
    { sources: [...sources], name, preview },
    { timeoutMs: 30_000 },
  );
}

/** A Home Assistant device is the catalog's: it cannot be combined (docs/API.md 12.3). */
export function combinable(device: Device): boolean {
  return device.type !== 'HomeAssistant';
}
