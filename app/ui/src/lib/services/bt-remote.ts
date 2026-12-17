import type { HubHttpClient } from './http';
import type { BtRemoteMap, BtRemoteStatus } from './types';

/**
 * The Bluetooth LE remote (Homatics B25, docs/API.md 6.6 and 6.7): the scan for remotes in range,
 * pinning one, and the map of its keys for each activity.
 */
export type BtRemoteHttp = Pick<HubHttpClient, 'get' | 'post'>;

export function getBtRemoteStatus(http: BtRemoteHttp): Promise<BtRemoteStatus> {
  return http.get<BtRemoteStatus>('/api/remote-status');
}

/** Scans for 8 s; `getBtRemoteStatus` lists what it finds. */
export function startBtRemoteScan(http: BtRemoteHttp): Promise<unknown> {
  return http.post('/api/remote-scan');
}

export function stopBtRemoteScan(http: BtRemoteHttp): Promise<unknown> {
  return http.post('/api/remote-scan-stop');
}

/** Pins the remote and opens a 120 s window for it to bond. */
export function pairBtRemote(http: BtRemoteHttp, addr: string): Promise<unknown> {
  return http.post('/api/remote-pair', { bdaddr: addr });
}

/** Forgets the pinned remote: its address, its bond and its link. The key map stays. */
export function unpairBtRemote(http: BtRemoteHttp): Promise<unknown> {
  return http.post('/api/remote-unpair');
}

export function getBtRemoteMap(http: BtRemoteHttp): Promise<BtRemoteMap> {
  return http.get<BtRemoteMap>('/api/remote-mapping');
}

/** Stores the whole map, which replaces the Hub's file. */
export function saveBtRemoteMap(http: BtRemoteHttp, map: BtRemoteMap): Promise<unknown> {
  return http.post('/api/remote-mapping-save', map);
}
