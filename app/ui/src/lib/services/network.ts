import type { HubHttpClient } from './http';
import type { NetworkStatus } from './types';

/** The Hub's network (docs/API.md 1.5). */
export function getNetworkStatus(http: Pick<HubHttpClient, 'get'>): Promise<NetworkStatus> {
  return http.get<NetworkStatus>('/api/network-status');
}
