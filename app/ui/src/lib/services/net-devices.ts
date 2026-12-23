import { saveDevice } from './devices';
import type { HubHttpClient } from './http';
import type { NetConnectionSave } from './types';

type NetHttp = Pick<HubHttpClient, 'post'>;

/** An HTTP or TCP connection, of a device of that type or one of a combined device's two. */
export type NetTransport = 'http' | 'tcp';

/** Saves a connection: a combined device keeps it in its `http` or `tcp` object (3.10). */
export function saveNetConnection(
  http: NetHttp,
  deviceId: string,
  connection: NetConnectionSave,
  combined?: NetTransport,
): Promise<void> {
  return saveDevice(http, deviceId, combined ? { [combined]: connection } : connection).then(
    () => undefined,
  );
}

/** What a test run said (docs/API.md 3.9): `ok` false with `error` when it failed. */
export interface NetTestResult {
  ok: boolean;
  status?: number;
  error?: string;
  /** The start of the answer, 512 bytes at most. */
  response?: string;
  /** SHA-256 of the server's public key, over TLS. */
  tlsFingerprint?: string;
  /** This run pinned the key. */
  pinned?: boolean;
}

/** The Hub waits up to about four times `netTimeoutMs` (15 s at most) for a run. */
const NET_TEST_TIMEOUT_MS = 65_000;

/**
 * Runs a command of the device now, or without one the connection and TLS handshake only, of
 * the combined device's `transport` (`POST /api/device-net-test`). The Hub answers the run's
 * failure with `ok` false, which this resolves to; it rejects only when the call itself fails.
 */
export function testNet(
  http: NetHttp,
  deviceId: string,
  run: { command?: string; transport?: NetTransport } = {},
): Promise<NetTestResult> {
  return http.post<NetTestResult>(
    '/api/device-net-test',
    { id: deviceId, ...run },
    { timeoutMs: NET_TEST_TIMEOUT_MS },
  );
}

/** Forgets the key pinned for the connection's host and port; resolves to whether one was. */
export async function forgetNetPin(
  http: NetHttp,
  deviceId: string,
  transport?: NetTransport,
): Promise<boolean> {
  const reply = await http.post<{ removed?: boolean }>('/api/device-net-pin-forget', {
    id: deviceId,
    ...(transport && { transport }),
  });
  return reply.removed === true;
}
