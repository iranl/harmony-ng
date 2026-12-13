import type { HubHttpClient } from './http';
import type { HubServices, RfRemoteConfig, RfStatus } from './types';

/**
 * The Harmony RF remotes (docs/API.md 7): the Hub's radio, its six remote slots, their settings
 * and the RF firmware update. Every `/api/rf/...` call goes to `hub_rf`; while it does not run,
 * the Hub answers any of them with the stopped status (7.1), so callers check `running` first.
 */
export type RfHttp = Pick<HubHttpClient, 'get' | 'post'>;

/** `slot` is 1 to 6; unpair and sleep also take 0, every remote. */
const slotQuery = (slot: number) => `?slot=${slot}`;

/** Pushing settings over RF waits for the remote's acknowledgement: longer than a plain call. */
const RF_PUSH_TIMEOUT_MS = 20000;

export function getRfStatus(http: RfHttp): Promise<RfStatus> {
  return http.get<RfStatus>('/api/rf/status');
}

export function getServices(http: RfHttp): Promise<HubServices> {
  return http.get<HubServices>('/api/services');
}

/** Turns the RF service on or off (docs/API.md 1.6). */
export function setRfService(http: RfHttp, enable: boolean): Promise<unknown> {
  return http.post('/api/services/rf-toggle', { enable });
}

/** Opens the pairing window for 30 s; the remote that pairs goes to `slot` (7.2). */
export function pairRemote(http: RfHttp, slot: number): Promise<unknown> {
  return http.post(`/api/rf/pair${slotQuery(slot)}`);
}

export function stopPairing(http: RfHttp): Promise<unknown> {
  return http.post('/api/rf/stop-pair');
}

export function unpairRemote(http: RfHttp, slot: number): Promise<unknown> {
  return http.post(`/api/rf/unpair${slotQuery(slot)}`);
}

/** Turns the remote's screen on; the Hub tries for about 10 s in the background (7.2). */
export function wakeRemote(http: RfHttp, slot: number): Promise<unknown> {
  return http.post(`/api/rf/wake${slotQuery(slot)}`);
}

export function sleepRemote(http: RfHttp, slot: number): Promise<unknown> {
  return http.post(`/api/rf/sleep${slotQuery(slot)}`);
}

/** Shows the Hub's current activity on the remotes again. `GET` only: a `POST` does nothing. */
export function syncRemotes(http: RfHttp): Promise<unknown> {
  return http.get('/api/rf/sync');
}

/** Sends the Hub's configuration to every paired remote (7.4). */
export function pushRemoteConfig(http: RfHttp): Promise<unknown> {
  return http.post('/api/rf/push-config');
}

/** Asks the remote to send its own settings back to the Hub (7, `pull-config`). */
export function pullRemoteConfig(http: RfHttp, slot: number): Promise<unknown> {
  return http.post(`/api/rf/pull-config${slotQuery(slot)}`);
}

export function getRemoteConfig(http: RfHttp, slot: number): Promise<RfRemoteConfig> {
  return http.get<RfRemoteConfig>(`/api/rf/remote-config${slotQuery(slot)}`);
}

/** Stores the whole settings file and pushes it to the remote; an asleep remote gets it later. */
export function saveRemoteConfig(
  http: RfHttp,
  slot: number,
  config: RfRemoteConfig,
): Promise<unknown> {
  return http.post(`/api/rf/remote-config${slotQuery(slot)}`, config, {
    timeoutMs: RF_PUSH_TIMEOUT_MS,
  });
}

/** Starts the RF firmware update of a touchscreen remote (7.5); progress comes in `ota`. */
export function startRemoteUpdate(http: RfHttp, slot: number): Promise<unknown> {
  return http.post(`/api/rf/ota-start${slotQuery(slot)}`);
}
