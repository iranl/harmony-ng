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
