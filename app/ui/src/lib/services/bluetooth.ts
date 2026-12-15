import type { HubHttpClient } from './http';
import type { BtPage, BtPairingRequest, BtStatus } from './types';

/**
 * The Hub as a Bluetooth keyboard (docs/API.md 6.1 to 6.5a): `hub_btstack`'s status, pairing mode
 * with its PIN, and the hosts it paired with. The status is also pushed as `bt_status` (10.11).
 */
export type BluetoothHttp = Pick<HubHttpClient, 'get' | 'post'>;

export function getBtStatus(http: BluetoothHttp): Promise<BtStatus> {
  return http.get<BtStatus>('/api/bt-status');
}

/** Turns pairing mode on for 180 s; it disconnects the connected hosts (6.2). */
export function startBtPairing(http: BluetoothHttp, request: BtPairingRequest): Promise<unknown> {
  return http.post('/api/bt-pairing', { enable: true, ...request });
}

export function stopBtPairing(http: BluetoothHttp): Promise<unknown> {
  return http.post('/api/bt-pairing', { enable: false });
}

/** The code the host shows while it waits (6.2a): 1 to 16 digits, sent as a string. */
export function sendBtPin(http: BluetoothHttp, pin: string): Promise<unknown> {
  return http.post('/api/bt-pairing-pin', { pin });
}

/** Rejects the held PIN request; the host has to start its pairing again. */
export function cancelBtPin(http: BluetoothHttp): Promise<unknown> {
  return http.post('/api/bt-pairing-pin', { cancel: true });
}

/** Connects a paired host; `pages` changes the pages it gets from now on (6.3). */
export function connectBtHost(
  http: BluetoothHttp,
  addr: string,
  pages?: readonly BtPage[],
): Promise<unknown> {
  return http.post('/api/bt-connect', { bdaddr: addr, ...(pages && { pages }) });
}

/** Disconnects one host, or every connected host without an address (6.4). */
export function disconnectBtHost(http: BluetoothHttp, addr?: string): Promise<unknown> {
  return http.post('/api/bt-disconnect', addr ? { bdaddr: addr } : {});
}

/** Links a device to a host; an empty address removes the device's link (6.5). */
export function linkBtDevice(
  http: BluetoothHttp,
  deviceId: string,
  addr: string,
): Promise<unknown> {
  return http.post('/api/bt-link-device', { deviceId, bdaddr: addr });
}

/** Deletes the host's pairing and the links of its devices (6.5a). Admin only. */
export function forgetBtHost(http: BluetoothHttp, addr: string): Promise<unknown> {
  return http.post('/api/bt-forget-host', { addr });
}

/**
 * Has the Hub connect to a host again, waiting `delay` seconds first and trying for `duration`
 * seconds (docs/API.md 1.9, `POST /api/bt/reconnect`), as a device's trigger command does.
 */
export function reconnectBtHost(
  http: BluetoothHttp,
  addr: string,
  { duration, delay }: { duration: number; delay: number },
): Promise<unknown> {
  return http.post('/api/bt/reconnect', { target: addr, duration, delay });
}
