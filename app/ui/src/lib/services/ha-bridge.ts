import type { HubHttpClient } from './http';

/** The Home Assistant bridge (docs/API.md 12.6): every role may read it. */
export interface HaBridgeStatus {
  connected: boolean;
  /** The stored instance id; null when none is stored. */
  instance: string | null;
  /** The stored instance's name; null when none is stored. */
  name: string | null;
  /** When the bridge connected or last left (Unix seconds); null while none is stored or it never connected. */
  since: number | null;
  /** The `HomeAssistant` devices the Hub keeps. */
  devices: number;
  notExported: number;
}

/** Answer of `POST /api/ha-bridge/forget` (docs/API.md 12.6). */
export interface HaBridgeForgetResponse {
  ok: boolean;
  removed: number;
  kept: number;
}

export function getHaBridge(http: Pick<HubHttpClient, 'get'>): Promise<HaBridgeStatus> {
  return http.get<HaBridgeStatus>('/api/ha-bridge');
}

/** The icons the touchscreen remotes draw for Home Assistant, by level: only those chosen. */
export interface HaBridgeIcons {
  ok: boolean;
  icons: Readonly<Record<string, string>>;
}

export function getHaIcons(http: Pick<HubHttpClient, 'get'>): Promise<HaBridgeIcons> {
  return http.get<HaBridgeIcons>('/api/ha-bridge/icons');
}

/**
 * Sets the icon of each level named, `''` for the remote's own, and sends them to the remotes;
 * admin only. The other levels keep theirs. The answer has all the icons then chosen.
 */
export function setHaIcons(
  http: Pick<HubHttpClient, 'post'>,
  icons: Readonly<Record<string, string>>,
): Promise<HaBridgeIcons> {
  return http.post<HaBridgeIcons>('/api/ha-bridge/icons', { icons });
}

/** Forgets the stored instance and disconnects the bridge; admin only (docs/API.md 12.6). */
export function forgetHaBridge(http: Pick<HubHttpClient, 'post'>): Promise<HaBridgeForgetResponse> {
  return http.post<HaBridgeForgetResponse>('/api/ha-bridge/forget', {});
}
