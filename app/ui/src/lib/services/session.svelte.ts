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
import type { AuthMe, AuthProvider, AuthToken, UserRole } from './types';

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

/** The reasons the Hub sends back from a single sign-on (docs/API.md 11.7), and `handoff`. */
export type SsoFailureCode =
  | 'state'
  | 'denied'
  | 'provider'
  | 'id_token'
  | 'clock'
  | 'no_role'
  | 'disabled'
  | 'auth_off'
  | 'locked'
  | 'handoff'
  | 'internal';

const SSO_FAILURE_CODES: readonly string[] = [
  'state',
  'denied',
  'provider',
  'id_token',
  'clock',
  'no_role',
  'disabled',
  'auth_off',
  'locked',
  'handoff',
];

/**
 * The provider's login came back (docs/API.md 11.7): `#oidc_handoff=<code>` to trade for a
 * session, or `#oidc_error=<reason>`. Removes the fragment from the address, before the router
 * reads it; null when the address holds neither.
 */
export function takeSsoReturn(
  location: Pick<Location, 'hash' | 'pathname' | 'search'> = window.location,
  history: Pick<History, 'replaceState'> = window.history,
): { handoff: string } | { failure: SsoFailureCode } | null {
  const match = /^#oidc_(handoff|error)=([A-Za-z0-9_]{1,64})$/.exec(location.hash);
  if (!match) return null;
  history.replaceState(null, '', location.pathname + location.search);
  if (match[1] === 'handoff') return { handoff: match[2] };
  return {
    failure: SSO_FAILURE_CODES.includes(match[2]) ? (match[2] as SsoFailureCode) : 'internal',
  };
}

/** Why a sign-in failed, for the card's inline error. */
export type SignInFailure =
  | { reason: 'invalid' }
  | { reason: 'sso'; code: SsoFailureCode }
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
  /** A single sign-on that came back refused, shown on the sign-in card until the next try. */
  ssoFailure = $state<SignInFailure | null>(null);
  private reading: { baseUrl: string; token: string | null; done: Promise<void> } | null = null;

  constructor(
    private readonly http: SessionHttp,
    private readonly storage: KeyValueStorage,
    private readonly hub: SessionHub = PAGE_HUB,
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
    this.ssoFailure = null;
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

  /**
   * `GET /api/auth/providers`: the single sign-on buttons of the sign-in card. Only for the Hub
   * that serves the page: the provider sends the browser back to that Hub's page, never to a
   * saved Hub or a wrapped app. Empty when there are none or the Hub is older.
   */
  async providers(): Promise<AuthProvider[]> {
    if (this.http.baseUrl !== '' || this.hub.tokenIdKey) return [];
    try {
      const reply = await this.http.get<{ providers?: AuthProvider[] }>('/api/auth/providers', {
        auth: false,
      });
      return Array.isArray(reply.providers) ? reply.providers : [];
    } catch {
      return [];
    }
  }

  /**
   * The return of a single sign-on ({@link takeSsoReturn}). A handoff code is traded for a
   * session, kept like the one of a password login; call it before {@link start}, which then
   * reads the account. A refusal stays in {@link ssoFailure} for the sign-in card.
   */
  async finishSso(ret: { handoff: string } | { failure: SsoFailureCode }): Promise<void> {
    if ('failure' in ret) {
      this.ssoFailure = { reason: 'sso', code: ret.failure };
      return;
    }
    if (this.http.baseUrl !== '' || this.hub.tokenIdKey) return;
    try {
      const reply = await this.http.post<AuthToken>(
        '/api/auth/oidc/handoff',
        { code: ret.handoff },
        { auth: false },
      );
      this.storage.set(this.hub.tokenKey, reply.access_token);
    } catch {
      this.ssoFailure = { reason: 'sso', code: 'handoff' };
    }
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
    const token = this.http.token;
    const tokenId = this.hub.tokenIdKey ? this.storage.get(this.hub.tokenIdKey) : null;
    this.end();
    // A session the Hub could not end still ends 24 h after the login; an app token it could not
    // delete stays in its list, where an admin can revoke it.
    if (token) await endLogin(this.http, { token, tokenId });
  }

  private end(): void {
    this.storage.remove(this.hub.tokenKey);
    if (this.hub.tokenIdKey) this.storage.remove(this.hub.tokenIdKey);
    this.http.setToken(null);
    this.set('signed-out', null, null);
  }

  private set(status: SessionStatus, username: string | null, role: UserRole | null): void {
    this.status = status;
    this.username = username;
    this.role = role;
  }
}
