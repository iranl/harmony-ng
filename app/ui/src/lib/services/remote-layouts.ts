import { isRecord } from '../util/guards';
import type { HubHttpClient } from './http';

/**
 * One button of a remote layout, as the legacy remote engine stores it: the device and command it
 * sends, its caption and, when the button editor set them, its style and whether a held press
 * repeats. A combined device's command also names its id, transport and plugin (docs/API.md 3.10).
 */
export interface LayoutButton {
  deviceId: string;
  command: string;
  label?: string;
  variant?: string;
  holdRepeat?: boolean;
  commandId?: string;
  transport?: string;
  plugin?: string;
  [key: string]: unknown;
}

/** A layout: the buttons of the legacy 5 by 8 grid, an empty slot as null. */
export interface RemoteLayout {
  grid?: Array<LayoutButton | null>;
  [key: string]: unknown;
}

/**
 * `GET /api/ui-remote-layout` (docs/API.md 7): the layouts the web and Android remotes share, by
 * `activity_<id>` or `device_<id>`. The Hub stores the body it was sent as it is.
 */
export interface RemoteLayouts {
  layouts?: Record<string, RemoteLayout>;
  [key: string]: unknown;
}

export function getRemoteLayouts(http: Pick<HubHttpClient, 'get'>): Promise<RemoteLayouts> {
  return http.get<RemoteLayouts>('/api/ui-remote-layout');
}

/** The key of an activity's or a device's layout. */
export function layoutKey(scope: 'activity' | 'device', id: string): string {
  return `${scope}_${id}`;
}

/** The key of the web remote's own layout, beside the legacy one of `key` (docs/API.md 7.6). */
export const webLayoutKey = (key: string): string => `web_${key}`;

/** The Hub takes and reads less than this (docs/API.md 7.6): 256 KB for every layout together. */
export const LAYOUTS_LIMIT = 262144;

/** The layouts of all remotes together no longer fit in the Hub's file. */
export class LayoutsTooLargeError extends Error {}

/**
 * `POST /api/ui-remote-layout`: the Hub stores the whole body as one file, so the layouts are read
 * first and `change` returns them all, those it does not know included. A failed read throws
 * before anything is sent, which would drop every other layout. Returns what the Hub now holds, or
 * null, with nothing sent, when `change` returns null.
 */
export async function changeRemoteLayouts(
  http: Pick<HubHttpClient, 'get' | 'post'>,
  change: (layouts: Record<string, RemoteLayout>) => Record<string, RemoteLayout> | null,
): Promise<Record<string, RemoteLayout> | null> {
  const stored = await getRemoteLayouts(http);
  const layouts = change(isRecord(stored.layouts) ? stored.layouts : {});
  if (!layouts) return null;
  const next = { ...stored, layouts };
  if (new TextEncoder().encode(JSON.stringify(next)).length >= LAYOUTS_LIMIT) {
    throw new LayoutsTooLargeError();
  }
  await http.post('/api/ui-remote-layout', next);
  return layouts;
}
