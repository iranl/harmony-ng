/**
 * The signed-in account (docs/API.md 11.2 and 11.6, docs/UI_DESIGN.md 7.7 and 10.3).
 *
 * The session token is kept in the app storage, so a reload keeps the user signed in until the
 * token ends (24 h after the login, or earlier on the Hub). Any 401 ends the session here: the
 * shell then shows the sign-in card over the current screen, and the same screen comes back once
 * the user signed in again, since the route does not change.
 */
import { createAppLogin, endLogin, type HubLogin } from './app-token';
import { HubError, type HubHttpClient } from './http';
import type { KeyValueStorage } from './storage';
import type { AuthMe, AuthToken, UserRole } from './types';

/** Key within the app storage prefix of the token for the Hub that serves the page. */
export const SESSION_TOKEN_KEY = 'session.token';

/** The storage key of a Hub's session token: one per saved Hub (hubs.svelte.ts), null the page's. */
export function sessionTokenKey(hubId: string | null): string {
  return hubId === null ? SESSION_TOKEN_KEY : `${SESSION_TOKEN_KEY}.${hubId}`;
}

/** The storage key of the id of a saved Hub's app token (app-token.ts). */
export function appTokenIdKey(hubId: string): string {
  return `session.token_id.${hubId}`;
}

/** Which Hub the session is for: `HubsStore` gives the active one. */
export interface SessionHub {
  readonly tokenKey: string;
  /**
   * Set for a saved Hub: signing in keeps an app token there, whose id is kept under this key
   * (app-token.ts). Absent or null for the Hub that serves the page, which keeps a session.
   */
  readonly tokenIdKey?: string | null;
}

const PAGE_HUB: SessionHub = { tokenKey: SESSION_TOKEN_KEY };

/**
 * `unknown` until the Hub answered (or while it is out of reach), `open` when sign-in is off on
 * the Hub (everybody is admin), `signed-in` with a valid session, `signed-out` when one is needed.
 */
export type SessionStatus = 'unknown' | 'open' | 'signed-in' | 'signed-out';

/** Why a sign-in failed, for the card's inline error. */
export type SignInFailure =
  | { reason: 'invalid' }
  | { reason: 'locked'; retryAfter: number }
  | { reason: 'unreachable' }
  | { reason: 'failed'; message: string };

export class SignInError extends Error {
  constructor(readonly failure: SignInFailure) {
    super(failure.reason);
    this.name = 'SignInError';
  }
}

export type SessionHttp = Pick<
  HubHttpClient,
  'baseUrl' | 'token' | 'setToken' | 'setOnUnauthorized' | 'get' | 'post' | 'request'
>;

/** Why a login failed, from the `HubError` of `POST /api/auth/token`. */
export function signInFailure(error: unknown): SignInFailure {
  if (!(error instanceof HubError)) return { reason: 'failed', message: String(error) };
  if (error.kind === 'unauthorized') return { reason: 'invalid' };
  if (error.kind === 'http' && error.status === 429) {
    const retryAfter = Number((error.data as { retry_after?: unknown } | undefined)?.retry_after);
    return { reason: 'locked', retryAfter: Number.isFinite(retryAfter) ? retryAfter : 30 };
  }
  if (error.kind === 'network' || error.kind === 'timeout') return { reason: 'unreachable' };
  return { reason: 'failed', message: error.message };
}

export class SessionStore {
  status = $state<SessionStatus>('unknown');
  username = $state<string | null>(null);
  role = $state<UserRole | null>(null);
  private reading: { baseUrl: string; token: string | null; done: Promise<void> } | null = null;

  constructor(
    private readonly http: SessionHttp,
    private readonly storage: KeyValueStorage,
    private readonly hub: SessionHub = PAGE_HUB,
    private readonly native: { signOut(): Promise<void> } | null = null,
  ) {}

  /**
   * Ends the session on any 401, then takes the active Hub's session ({@link useHub}). Call once
   * before the shell mounts: the Hub store's socket then opens with the token.
   */
  start(): Promise<void> {
    this.http.setOnUnauthorized(() => this.end());
    return this.useHub();
  }

  /**
   * Gives the HTTP client the token kept for the active Hub, at once, then asks that Hub who the
   * user is. After a Hub switch, call it right after the client's `setBaseUrl()`, as
   * `selectAppHub()` does.
   */
  useHub(): Promise<void> {
    // Native account selection owns its token. Never load a browser session over it.
    if (this.native) return this.refresh();
    this.http.setToken(this.storage.get(this.hub.tokenKey));
    this.set('unknown', null, null);
    return this.refresh();
  }

  /**
   * Reads `GET /api/auth/me`. Out of reach: the status stays as it is (the banner says so). A call
   * while a read of the same Hub with the same token is under way shares it: the shell asks again
   * when the Hub connects, which often happens before the read of start() is back. After a Hub
   * switch or a new token, a new read starts: the one under way answers for the previous state.
   */
  refresh(): Promise<void> {
    const { baseUrl, token } = this.http;
    const current = this.reading;
    if (current !== null && current.baseUrl === baseUrl && current.token === token) {
      return current.done;
    }
    const reading = { baseUrl, token, done: Promise.resolve() };
    reading.done = this.readMe(baseUrl, token).finally(() => {
      if (this.reading === reading) this.reading = null;
    });
    this.reading = reading;
    return reading.done;
  }

  private async readMe(baseUrl: string, token: string | null): Promise<void> {
    let me: AuthMe;
    try {
      me = await this.http.get<AuthMe>('/api/auth/me');
    } catch {
      // A 401 already ended the session through the hook.
      return;
    }
    // Signed in or out, or another Hub, meanwhile: this answer is about the previous one.
    if (this.http.token !== token || this.http.baseUrl !== baseUrl) return;
    if (!me.auth_enabled) this.set('open', me.username ?? null, 'admin');
    else if (me.authenticated) this.set('signed-in', me.username ?? null, me.role ?? 'user');
    else this.end();
  }

  /**
   * `POST /api/auth/token`; on a saved Hub, an app token made with it ({@link SessionHub}).
   * Rejects with a {@link SignInError}.
   */
  async signIn(username: string, password: string): Promise<void> {
    if (this.native) throw new Error('Use the native account picker');
    const { baseUrl } = this.http;
    const { tokenKey, tokenIdKey } = this.hub;
    let login: HubLogin | null;
    try {
      login = tokenIdKey
        ? await createAppLogin(this.http, username, password)
        : await this.openSession(username, password);
    } catch (error) {
      throw new SignInError(signInFailure(error));
    }
    // Another Hub chosen meanwhile: this token belongs to the one left, whose session is kept as
    // it was; the new Hub's own session is already being read (useHub).
    if (this.http.baseUrl !== baseUrl) return;
    if (login === null) {
      // Sign-in was turned off on the Hub meanwhile: nothing to keep.
      await this.refresh();
      return;
    }
    this.storage.set(tokenKey, login.token);
    if (tokenIdKey && login.tokenId) this.storage.set(tokenIdKey, login.tokenId);
    this.http.setToken(login.token);
    this.set('signed-in', login.username, login.role);
  }

  private async openSession(username: string, password: string): Promise<HubLogin> {
    const reply = await this.http.post<AuthToken>(
      '/api/auth/token',
      { username, password },
      { auth: false },
    );
    return { token: reply.access_token, tokenId: null, username: reply.username, role: reply.role };
  }

  /**
   * Ends the session on this device first, so a slow or failed call never leaves the user signed
   * in here, then on the Hub with the token it held: a logout, or the app token deleted.
   */
  async signOut(): Promise<void> {
    if (this.native) {
      this.set('signed-out', null, null);
      await this.native.signOut();
      return;
    }
    const token = this.http.token;
    const tokenId = this.hub.tokenIdKey ? this.storage.get(this.hub.tokenIdKey) : null;
    this.end();
    // A session the Hub could not end still ends 24 h after the login; an app token it could not
    // delete stays in its list, where an admin can revoke it.
    if (token) await endLogin(this.http, { token, tokenId });
  }

  private end(): void {
    if (!this.native) {
      this.storage.remove(this.hub.tokenKey);
      if (this.hub.tokenIdKey) this.storage.remove(this.hub.tokenIdKey);
    }
    this.http.setToken(null);
    this.set('signed-out', null, null);
  }

  private set(status: SessionStatus, username: string | null, role: UserRole | null): void {
    this.status = status;
    this.username = username;
    this.role = role;
  }
}
