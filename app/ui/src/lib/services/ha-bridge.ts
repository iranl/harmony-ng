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

/** Forgets the stored instance and disconnects the bridge; admin only (docs/API.md 12.6). */
export function forgetHaBridge(http: Pick<HubHttpClient, 'post'>): Promise<HaBridgeForgetResponse> {
  return http.post<HaBridgeForgetResponse>('/api/ha-bridge/forget', {});
}
