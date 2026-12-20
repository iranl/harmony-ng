/**
 * Typed client for the Hub REST API.
 *
 * The behaviour mirrors the legacy web and Android clients (android-app/src/api/api_core.js):
 * a 12 s default timeout, `Authorization: Bearer <token>`, a 401 that wakes an auth hook, and a
 * readable message taken from the Hub's `error` / `message` / `reply` field.
 */
import { isRecord } from '../util/guards';
import type { HealthResponse } from './types';

export type HubErrorKind = 'network' | 'timeout' | 'http' | 'unauthorized' | 'parse';

export interface HubErrorOptions {
  status?: number | null;
  /** Parsed body of the failed response, when there was one. */
  data?: unknown;
  cause?: unknown;
  /** True when the caller's own AbortSignal cancelled the request. */
  cancelled?: boolean;
}

/** The single error type every Hub request rejects with. */
export class HubError extends Error {
  readonly kind: HubErrorKind;
  readonly status: number | null;
  readonly data: unknown;
  readonly cancelled: boolean;

  constructor(kind: HubErrorKind, message: string, options: HubErrorOptions = {}) {
    super(message, { cause: options.cause });
    this.name = 'HubError';
    this.kind = kind;
    this.status = options.status ?? null;
    this.data = options.data;
    this.cancelled = options.cancelled ?? false;
  }
}

/** The request never got an answer: the Hub is out of reach, or restarting. */
export function hubUnreachable(error: unknown): boolean {
  return error instanceof HubError && (error.kind === 'network' || error.kind === 'timeout');
}

/** The part of `fetch` the client uses, so a test or a Tauri host can supply its own. */
export type HubFetch = (input: string, init: RequestInit) => Promise<Response>;

export interface HubHttpOptions {
  /**
   * Origin of the active Hub, for example `http://192.168.1.20:8089`. Empty (the default) keeps
   * the same origin, which is how the Hub serves the web UI itself.
   */
  baseUrl?: string;
  /** Bearer token, with or without the `Bearer ` prefix. */
  token?: string | null;
  /** Default per-request timeout; 12000 ms as the legacy clients. */
  timeoutMs?: number;
  /** Custom fetch implementation (tests, Tauri); defaults to the global `fetch`. */
  fetch?: HubFetch;
  /**
   * Called once for every 401 for the current Hub and token before the request rejects. An
   * exception from the hook is reported as an uncaught error and never replaces the request's
   * `HubError`.
   */
  onUnauthorized?: (() => void) | null;
}

export interface HubRequestOptions {
  method?: string;
  /** Objects are serialised as JSON; strings are sent unchanged. */
  body?: unknown;
  headers?: Record<string, string>;
  /** Caller cancellation, combined with the timeout. */
  signal?: AbortSignal;
  /** Overrides the client default for this call. `0` disables the timeout. */
  timeoutMs?: number;
  /** Set to false for `/health`, which needs no credentials (docs/API.md 1.1). */
  auth?: boolean;
  /** Lets the request finish after the page is closed, for a last word to the Hub. */
  keepalive?: boolean;
}

const DEFAULT_TIMEOUT_MS = 12000;

/** `pat_...` becomes `Bearer pat_...`; an already prefixed token is kept as it is. */
export function normalizeBearerToken(token: string): string {
  return /^Bearer\s/i.test(token) ? token : `Bearer ${token}`;
}

function joinUrl(baseUrl: string, path: string): string {
  if (!baseUrl) return path;
  const base = baseUrl.replace(/\/+$/, '');
  return path.startsWith('/') ? `${base}${path}` : `${base}/${path}`;
}

function isAbortError(error: unknown): boolean {
  return isRecord(error) && error.name === 'AbortError';
}

function isJsonContentType(contentType: string): boolean {
  const mime = contentType.split(';')[0].trim().toLowerCase();
  return mime === 'application/json' || mime.endsWith('+json');
}

function errorMessage(data: unknown, text: string, status: number): string {
  if (isRecord(data)) {
    for (const key of ['error', 'message', 'reply']) {
      const value = data[key];
      if (typeof value === 'string' && value.length > 0) return value;
    }
  }
  const trimmed = text.trim();
  // The legacy client shows a short text body, but never an HTML error page.
  if (trimmed && trimmed.length <= 200 && !trimmed.startsWith('<')) return trimmed;
  return `HTTP ${status}`;
}

/** JSON client for one Hub. `baseUrl` and `token` can change when the active Hub or login does. */
export class HubHttpClient {
  private readonly tokenListeners = new Set<(token: string | null) => void>();
  private contextVersion = 0;
  private base: string;
  private bearerToken: string | null;
  private readonly timeoutMs: number;
  private readonly fetchImpl: HubFetch;
  private unauthorizedHook: (() => void) | null;

  constructor(options: HubHttpOptions = {}) {
    this.base = (options.baseUrl ?? '').replace(/\/+$/, '');
    this.bearerToken = options.token ? normalizeBearerToken(options.token) : null;
    this.timeoutMs = options.timeoutMs ?? DEFAULT_TIMEOUT_MS;
    this.fetchImpl = options.fetch ?? ((input, init) => globalThis.fetch(input, init));
    this.unauthorizedHook = options.onUnauthorized ?? null;
  }

  get baseUrl(): string {
    return this.base;
  }

  setBaseUrl(baseUrl: string): void {
    const next = baseUrl.replace(/\/+$/, '');
    if (next === this.base) return;
    this.base = next;
    this.contextVersion += 1;
    // Never carry a bearer token across Hub origins. Defer token listeners until
    // the caller supplies the new Hub's token or calls selectHub().
    this.bearerToken = null;
  }

  /** Switch a running client to another Hub atomically, including an open Hub (`token = null`). */
  selectHub(baseUrl: string, token: string | null = null): void {
    const previous = this.base;
    this.setBaseUrl(baseUrl);
    this.setToken(token);
    if (previous !== this.base && !token) {
      for (const listener of this.tokenListeners) listener(null);
    }
  }

  get token(): string | null {
    return this.bearerToken;
  }

  setToken(token: string | null): void {
    const next = token ? normalizeBearerToken(token) : null;
    if (next === this.bearerToken) return;
    this.bearerToken = next;
    this.contextVersion += 1;
    for (const listener of this.tokenListeners) listener(next);
  }

  onTokenChange(listener: (token: string | null) => void): () => void {
    this.tokenListeners.add(listener);
    return () => this.tokenListeners.delete(listener);
  }

  setOnUnauthorized(hook: (() => void) | null): void {
    this.unauthorizedHook = hook;
  }

  /**
   * Sends one request and resolves with its body: parsed JSON, or the raw text of a reply whose
   * content type is not JSON (`undefined` for an empty one). Without a content type, valid JSON
   * is parsed and other bodies stay as text. Text callers ask for `string`.
   */
  async request<T = unknown>(path: string, options: HubRequestOptions = {}): Promise<T> {
    const {
      response,
      body: text,
      contextVersion,
    } = await this.exchange(path, options, (r) => r.text());
    const bodyData = this.parseJson(text);
    this.throwIfFailed(response, text, bodyData, contextVersion);

    if (text.trim().length === 0) return undefined as T;
    const contentType = response.headers.get('content-type') ?? '';
    if (!contentType.trim()) return (bodyData === undefined ? text : bodyData) as T;
    if (!isJsonContentType(contentType)) return text as T;
    if (bodyData === undefined) {
      throw new HubError('parse', 'The Hub answered with invalid JSON', {
        status: response.status,
        data: text,
      });
    }
    return bodyData as T;
  }

  /** A GET whose answer is a file (an image the Hub fetched), with the errors of `request`. */
  async getBlob(
    path: string,
    options: Omit<HubRequestOptions, 'method' | 'body'> = {},
  ): Promise<Blob> {
    const { response, body, contextVersion } = await this.exchange(
      path,
      { ...options, method: 'GET' },
      (r) => r.blob(),
    );
    if (!response.ok) {
      const text = await body.text();
      this.throwIfFailed(response, text, this.parseJson(text), contextVersion);
    }
    return body;
  }

  /**
   * Sends one request and reads its body with `read`, under the timeout: a Hub that sends
   * headers then stalls fails the same way as one that never answers.
   */
  private async exchange<B>(
    path: string,
    options: HubRequestOptions,
    read: (response: Response) => Promise<B>,
  ): Promise<{ response: Response; body: B; contextVersion: number }> {
    const contextVersion = this.contextVersion;
    const method = options.method ?? 'GET';
    const timeoutMs = options.timeoutMs ?? this.timeoutMs;
    const caller = options.signal;

    if (caller?.aborted) {
      throw new HubError('network', 'Request cancelled', {
        cancelled: true,
        cause: caller.reason,
      });
    }

    const headers = new Headers(options.headers);
    if (!headers.has('Accept')) headers.set('Accept', 'application/json');
    if (options.auth !== false && this.bearerToken) {
      headers.set('Authorization', this.bearerToken);
    }

    let payload: string | undefined;
    if (options.body !== undefined) {
      payload = typeof options.body === 'string' ? options.body : JSON.stringify(options.body);
      if (!headers.has('Content-Type')) headers.set('Content-Type', 'application/json');
    }

    const controller = new AbortController();
    let timedOut = false;
    let timer: ReturnType<typeof setTimeout> | undefined;

    const forwardAbort = () => controller.abort(caller?.reason);
    caller?.addEventListener('abort', forwardAbort, { once: true });
    if (timeoutMs > 0) {
      timer = setTimeout(() => {
        timedOut = true;
        controller.abort();
      }, timeoutMs);
    }

    let response: Response;
    let body: B;
    try {
      response = await this.fetchImpl(joinUrl(this.base, path), {
        redirect: 'error',
        method,
        headers,
        body: payload,
        signal: controller.signal,
        ...(options.keepalive && { keepalive: true }),
      });
      body = await read(response);
    } catch (error) {
      if (timedOut) {
        throw new HubError('timeout', `The Hub did not answer within ${timeoutMs} ms`, {
          cause: error,
        });
      }
      if (caller?.aborted) {
        throw new HubError('network', 'Request cancelled', { cancelled: true, cause: error });
      }
      if (isAbortError(error)) {
        throw new HubError('timeout', `The Hub did not answer within ${timeoutMs} ms`, {
          cause: error,
        });
      }
      throw new HubError('network', 'Cannot reach the Hub', { cause: error });
    } finally {
      if (timer !== undefined) clearTimeout(timer);
      caller?.removeEventListener('abort', forwardAbort);
    }
    return { response, body, contextVersion };
  }

  /** Throws the HubError of a 401 or another failed status; a success passes. */
  private throwIfFailed(
    response: Response,
    text: string,
    bodyData: unknown,
    contextVersion: number,
  ): void {
    if (response.status === 401) {
      if (contextVersion === this.contextVersion) this.notifyUnauthorized();
      throw new HubError('unauthorized', errorMessage(bodyData, text, 401), {
        status: 401,
        data: bodyData,
      });
    }

    if (!response.ok) {
      throw new HubError('http', errorMessage(bodyData, text, response.status), {
        status: response.status,
        data: bodyData,
      });
    }
  }

  get<T = unknown>(path: string, options: Omit<HubRequestOptions, 'method'> = {}): Promise<T> {
    return this.request<T>(path, { ...options, method: 'GET' });
  }

  delete<T = unknown>(path: string, options: Omit<HubRequestOptions, 'method'> = {}): Promise<T> {
    return this.request<T>(path, { ...options, method: 'DELETE' });
  }

  post<T = unknown>(
    path: string,
    body?: unknown,
    options: Omit<HubRequestOptions, 'method' | 'body'> = {},
  ): Promise<T> {
    return this.request<T>(path, { ...options, method: 'POST', body });
  }

  /**
   * Sends a GET request and resolves with a binary {@link Blob}, preserving base URL, bearer auth,
   * timeout, caller cancellation and 401 unauthorized handling.
   */
  async getBlob(
    path: string,
    options: Omit<HubRequestOptions, 'method' | 'body'> = {},
  ): Promise<Blob> {
    const contextVersion = this.contextVersion;
    const timeoutMs = options.timeoutMs ?? this.timeoutMs;
    const caller = options.signal;

    if (caller?.aborted) {
      throw new HubError('network', 'Request cancelled', {
        cancelled: true,
        cause: caller.reason,
      });
    }

    const headers = new Headers(options.headers);
    if (options.auth !== false && this.bearerToken) {
      headers.set('Authorization', this.bearerToken);
    }

    const controller = new AbortController();
    let timedOut = false;
    let timer: ReturnType<typeof setTimeout> | undefined;

    const forwardAbort = () => controller.abort(caller?.reason);
    caller?.addEventListener('abort', forwardAbort, { once: true });
    if (timeoutMs > 0) {
      timer = setTimeout(() => {
        timedOut = true;
        controller.abort();
      }, timeoutMs);
    }

    let response: Response;
    try {
      response = await this.fetchImpl(joinUrl(this.base, path), {
        method: 'GET',
        headers,
        signal: controller.signal,
      });
      if (response.status === 401) {
        if (contextVersion === this.contextVersion) this.notifyUnauthorized();
        throw new HubError('unauthorized', `HTTP 401`, { status: 401 });
      }
      if (!response.ok) {
        const text = await response.text().catch(() => '');
        const bodyData = this.parseJson(text);
        throw new HubError('http', errorMessage(bodyData, text, response.status), {
          status: response.status,
          data: bodyData,
        });
      }
      return await response.blob();
    } catch (error) {
      if (error instanceof HubError) throw error;
      if (timedOut) {
        throw new HubError('timeout', `The Hub did not answer within ${timeoutMs} ms`, {
          cause: error,
        });
      }
      if (caller?.aborted) {
        throw new HubError('network', 'Request cancelled', { cancelled: true, cause: error });
      }
      if (isAbortError(error)) {
        throw new HubError('timeout', `The Hub did not answer within ${timeoutMs} ms`, {
          cause: error,
        });
      }
      throw new HubError('network', 'Cannot reach the Hub', { cause: error });
    } finally {
      if (timer !== undefined) clearTimeout(timer);
      caller?.removeEventListener('abort', forwardAbort);
    }
  }

  /**
   * True when `/health` answers as the Hub daemon (docs/API.md 1.1). A network failure, a timeout
   * or a non-Hub answer all mean "not reachable", which is what the connection banner needs.
   */
  async checkHealth(timeoutMs = 3000): Promise<boolean> {
    try {
      const health = await this.get<HealthResponse>('/health', { timeoutMs, auth: false });
      return health?.service === 'hub_daemon';
    } catch {
      return false;
    }
  }

  private notifyUnauthorized(): void {
    try {
      this.unauthorizedHook?.();
    } catch (error) {
      // The request must still reject with HubError; report the hook failure like an event listener.
      queueMicrotask(() => {
        throw error;
      });
    }
  }

  private parseJson(text: string): unknown {
    if (text.trim().length === 0) return undefined;
    try {
      return JSON.parse(text) as unknown;
    } catch {
      return undefined;
    }
  }
}
