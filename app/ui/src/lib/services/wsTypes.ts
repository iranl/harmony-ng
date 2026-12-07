import type { HubSnapshot } from './types';
import type { ResyncInfo, SequenceGap } from './wsProtocol';
import type { TransitionPollOptions } from './wsPolling';

export type HubWsState = 'idle' | 'connecting' | 'open' | 'closed' | 'paused';

/** The subset of `WebSocket` this client drives, so tests can inject a fake socket. */
export interface HubWebSocket {
  readonly readyState: number;
  onopen: ((event: Event) => void) | null;
  onmessage: ((event: MessageEvent) => void) | null;
  onclose: ((event: CloseEvent) => void) | null;
  onerror: ((event: Event) => void) | null;
  close(code?: number, reason?: string): void;
  send(data: string): void;
}

export interface VisibilitySource {
  readonly visibilityState: string;
  addEventListener(type: 'visibilitychange', listener: () => void): void;
  removeEventListener(type: 'visibilitychange', listener: () => void): void;
}

/** The browser `online` event source; `window` satisfies it. */
export interface OnlineSource {
  addEventListener(type: 'online', listener: () => void): void;
  removeEventListener(type: 'online', listener: () => void): void;
}

export interface ReconnectOptions {
  /** First retry delay; doubles on each failed attempt. */
  initialDelayMs: number;
  /** Upper bound of the backoff, after jitter. */
  maxDelayMs: number;
  /** Backoff multiplier. */
  factor: number;
  /** Fraction of the delay added or removed at random, 0 to 1. */
  jitter: number;
}

export interface HubWsOptions {
  /** `ws://hub:8089/ws`, or a function evaluated on every connection attempt. */
  url: string | (() => string);
  /** Token appended as `?token=`; a browser socket cannot send headers (API.md 11.4). */
  token?: string | null | (() => string | null);
  socketFactory?: (url: string) => HubWebSocket;
  reconnect?: Partial<ReconnectOptions>;
  /** HTTP `/health` probe used before reconnect attempts and on resume. */
  healthCheck?: (() => Promise<boolean>) | null;
  onStatus?: (state: HubWsState) => void;
  /** Opening failed or timed out; never called for a client-initiated cancellation. */
  onOpenFailure?: () => void;
  onSnapshot?: (snapshot: HubSnapshot) => void;
  onSequenceGap?: (gap: SequenceGap) => void;
  onResync?: (info: ResyncInfo) => void;
  onHealthResult?: (reachable: boolean) => void;
  onError?: (error: Error) => void;
  /** Defaults to `document` when available. `null` disables pause/resume. */
  visibility?: VisibilitySource | null;
  /** Defaults to `window` when available. `null` disables the half-open probe on `online`. */
  online?: OnlineSource | null;
  /** Ping timeout used to prove a resumed or reconnected socket still answers; 3000 by default. */
  probeTimeoutMs?: number;
  transitionPoll?: TransitionPollOptions | null;
  /** Source of randomness for the jitter, overridable in tests. */
  random?: () => number;
}
