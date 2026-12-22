import type { HubHttpClient } from './http';
import type {
  EthernetSaveRequest,
  EthernetSaveResponse,
  NetworkStatus,
  WifiCountryResponse,
  WifiRequest,
  WifiSaveRequest,
  WifiScanResponse,
} from './types';

type WriteHttp = Pick<HubHttpClient, 'post'>;

// A Wi-Fi test or a save that applies waits up to 12 s for the network (docs/API.md 8.2), and a
// scan for the access points to answer: the client's 12 s default would give up first.
const WIFI_TIMEOUT_MS = 30_000;

// A new country reconfigures the radio and waits for the link to come back before it answers.
const WIFI_COUNTRY_TIMEOUT_MS = 45_000;

/** The Hub's network (docs/API.md 1.5). */
export function getNetworkStatus(http: Pick<HubHttpClient, 'get'>): Promise<NetworkStatus> {
  return http.get<NetworkStatus>('/api/network-status');
}

/** Rewrites the whole `ethernet.conf`: a field left out gets its default, not its stored value. */
export function saveEthernet(
  http: WriteHttp,
  request: EthernetSaveRequest,
): Promise<EthernetSaveResponse> {
  return http.post<EthernetSaveResponse>('/api/ethernet-save', request);
}

export function scanWifi(http: Pick<HubHttpClient, 'get'>): Promise<WifiScanResponse> {
  return http.get<WifiScanResponse>('/api/wifi-scan', { timeoutMs: WIFI_TIMEOUT_MS });
}

/**
 * Joins the network: on success the Hub stays on it (a successful test is a switch), on failure
 * it goes back to the network it was on. The previous network stays stored as a fallback.
 */
export function testWifi(http: WriteHttp, request: WifiRequest): Promise<unknown> {
  return http.post('/api/wifi-test', request, { timeoutMs: WIFI_TIMEOUT_MS });
}

/** `apply` and `reboot` test the network first and change nothing when the test fails. */
export function saveWifi(http: WriteHttp, request: WifiSaveRequest): Promise<unknown> {
  return http.post('/api/wifi-save', request, { timeoutMs: WIFI_TIMEOUT_MS });
}

/**
 * Sets the Wi-Fi country, `""` for the world default. When the link does not come back with it,
 * the Hub puts the previous country back and answers `400`.
 */
export function setWifiCountry(http: WriteHttp, country: string): Promise<WifiCountryResponse> {
  return http.post<WifiCountryResponse>(
    '/api/wifi-country',
    { country },
    { timeoutMs: WIFI_COUNTRY_TIMEOUT_MS },
  );
}

/** Removes a fallback network; the Hub's own one and the one in use cannot be forgotten. */
export function forgetWifi(http: WriteHttp, ssid: string): Promise<unknown> {
  return http.post('/api/wifi-forget', { ssid });
}
