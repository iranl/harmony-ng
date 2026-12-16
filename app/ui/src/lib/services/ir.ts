import type { HubHttpClient, HubRequestOptions } from './http';

/**
 * Turns the IR capture mode on or off (docs/API.md 5.5): while it is on, every press the Hub's
 * receiver sees comes as an `ir_received` event. `keepalive` lets the request that turns it off
 * finish while the page closes.
 */
export function setIrCapture(
  http: Pick<HubHttpClient, 'post'>,
  enabled: boolean,
  options: Pick<HubRequestOptions, 'keepalive'> = {},
): Promise<{ ok: boolean; ir_capture: boolean }> {
  return http.post('/api/ir-capture', { enabled }, options);
}

/** One press learned by the Hub's receiver (docs/API.md 5.2a). */
export interface LearnedCode {
  nec?: string;
  keycode?: string;
  /** The whole press as Harmony raw timings: `F<carrier>P<mark>S<space>…`, in hex. */
  raw: string;
  carrier_hz?: number;
  /** Marks and spaces together. */
  pulses?: number;
  duration_us?: number;
  frames?: number;
}

/** How long the Hub listens, in seconds (1 to 30); the call waits a little longer for its answer. */
const LEARN_SECONDS = 10;
const LEARN_TIMEOUT_MS = 20_000;

/**
 * Listens on the Hub's receiver until a press comes (`POST /api/capture`). Rejects with `408`
 * when none came in time, `409` while another learn runs, `503` without a working receiver.
 */
export function learnIrCode(http: Pick<HubHttpClient, 'post'>): Promise<LearnedCode> {
  return http.post<LearnedCode>(
    '/api/capture',
    { timeout: LEARN_SECONDS },
    { timeoutMs: LEARN_TIMEOUT_MS },
  );
}

/** Sends a learned code once through the device's IR ports (`POST /api/ir-test-learned`). */
export function testLearnedCode(
  http: Pick<HubHttpClient, 'post'>,
  deviceId: string,
  code: string,
): Promise<unknown> {
  return http.post('/api/ir-test-learned', { deviceId, keycode: code });
}
