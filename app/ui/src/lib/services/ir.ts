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

/** A code a screen remote learned, waiting in the Hub's inbox (docs/API.md 5.2b). */
export interface RemoteLearnedCode {
  id: string;
  /** The remote's slot (1 to 6). */
  slot: number;
  /** Unix time, seconds. */
  learnedAt: number;
  /** Harmony raw timings, as `LearnedCode.raw`. */
  code: string;
}

/** The codes learned on the remotes, newest first (`GET /api/ir-learned`, admin). */
export async function remoteLearnedCodes(
  http: Pick<HubHttpClient, 'get'>,
): Promise<RemoteLearnedCode[]> {
  const reply = await http.get<{ codes?: RemoteLearnedCode[] }>('/api/ir-learned');
  return Array.isArray(reply?.codes) ? reply.codes : [];
}

/** Takes one code out of the inbox (`DELETE /api/ir-learned/<id>`). */
export function forgetRemoteLearned(
  http: Pick<HubHttpClient, 'delete'>,
  id: string,
): Promise<unknown> {
  return http.delete(`/api/ir-learned/${encodeURIComponent(id)}`);
}

/**
 * A raw code's carrier, pulses, length and frames, as the Hub reports a press it learned: the
 * carrier is the hex after `F` in Hz, a space of 20 ms or more ends a frame.
 */
export function learnedCodeStats(raw: string): LearnedCode {
  const out: LearnedCode = { raw, pulses: 0, duration_us: 0, frames: 0 };
  const carrier = /^[Ff]([0-9A-Fa-f]+)/.exec(raw);
  if (carrier) out.carrier_hz = parseInt(carrier[1], 16);
  let lastMark = false;
  for (const m of raw.matchAll(/([PpSs])([0-9A-Fa-f]+)/g)) {
    const us = parseInt(m[2], 16);
    out.pulses = (out.pulses ?? 0) + 1;
    out.duration_us = (out.duration_us ?? 0) + us;
    lastMark = m[1] === 'P' || m[1] === 'p';
    if (!lastMark && us >= 20_000) out.frames = (out.frames ?? 0) + 1;
  }
  if (lastMark) out.frames = (out.frames ?? 0) + 1;
  return out;
}
