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
