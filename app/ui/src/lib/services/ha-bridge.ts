import type { HubHttpClient } from './http';

/** The Home Assistant bridge (docs/API.md 12.6): every role may read it. */
export interface HaBridgeStatus {
  connected: boolean;
  /** The stored instance's name; null when none is stored. */
  name: string | null;
  /** The `HomeAssistant` devices the Hub keeps. */
  devices: number;
  notExported: number;
}

export function getHaBridge(http: Pick<HubHttpClient, 'get'>): Promise<HaBridgeStatus> {
  return http.get<HaBridgeStatus>('/api/ha-bridge');
}
