/**
 * The signed-in account (docs/API.md 11.2 and 11.6, docs/UI_DESIGN.md 7.7 and 10.3).
 *
 * The session token is kept in the app storage, so a reload keeps the user signed in until the
 * token ends (24 h after the login, or earlier on the Hub). Any 401 ends the session here: the
 * shell then shows the sign-in card over the current screen, and the same screen comes back once
 * the user signed in again, since the route does not change.
 */
import { HubError, type HubHttpClient } from './http';
import type { KeyValueStorage } from './storage';
import type { AuthMe, AuthToken, UserRole } from './types';

/** Key within the app storage prefix. */
export const SESSION_TOKEN_KEY = 'session.token';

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
  'token' | 'setToken' | 'setOnUnauthorized' | 'get' | 'post'
>;

function signInFailure(error: unknown): SignInFailure {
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
  private refreshing: Promise<void> | null = null;

  constructor(
    private readonly http: SessionHttp,
    private readonly storage: KeyValueStorage,
  ) {}

  /**
   * Gives the HTTP client the stored token and ends the session on any 401, then asks the Hub who
   * the user is. Call once before the shell mounts: the Hub store's socket then opens with the
   * token.
   */
  start(): Promise<void> {
    const token = this.storage.get(SESSION_TOKEN_KEY);
    if (token) this.http.setToken(token);
    this.http.setOnUnauthorized(() => this.end());
    return this.refresh();
  }

  /**
   * Reads `GET /api/auth/me`. Out of reach: the status stays as it is (the banner says so). A call
   * while a read is under way shares it: the shell asks again when the Hub connects, which often
   * happens before the read of start() is back.
   */
  refresh(): Promise<void> {
    this.refreshing ??= this.readMe().finally(() => (this.refreshing = null));
    return this.refreshing;
  }

  private async readMe(): Promise<void> {
    const token = this.http.token;
    let me: AuthMe;
    try {
      me = await this.http.get<AuthMe>('/api/auth/me');
    } catch {
      // A 401 already ended the session through the hook.
      return;
    }
    // Signed in or out meanwhile: this answer is about the previous token.
    if (this.http.token !== token) return;
    if (!me.auth_enabled) this.set('open', me.username ?? null, 'admin');
    else if (me.authenticated) this.set('signed-in', me.username ?? null, me.role ?? 'user');
    else this.end();
  }

  /** `POST /api/auth/token`; rejects with a {@link SignInError}. */
  async signIn(username: string, password: string): Promise<void> {
    let reply: AuthToken;
    try {
      reply = await this.http.post<AuthToken>(
        '/api/auth/token',
        { username, password },
        { auth: false },
      );
    } catch (error) {
      throw new SignInError(signInFailure(error));
    }
    this.storage.set(SESSION_TOKEN_KEY, reply.access_token);
    this.http.setToken(reply.access_token);
    this.set('signed-in', reply.username, reply.role);
  }

  /**
   * Ends the session on this device first, so a slow or failed call never leaves the user signed
   * in here, then ends it on the Hub (`POST /api/auth/logout`) with the token it held.
   */
  async signOut(): Promise<void> {
    const token = this.http.token;
    this.end();
    if (!token) return;
    try {
      await this.http.post('/api/auth/logout', undefined, {
        auth: false,
        headers: { Authorization: token },
      });
    } catch {
      // The session still ends on the Hub when it runs out, 24 h after the login.
    }
  }

  private end(): void {
    this.storage.remove(SESSION_TOKEN_KEY);
    this.http.setToken(null);
    this.set('signed-out', null, null);
  }

  private set(status: SessionStatus, username: string | null, role: UserRole | null): void {
    this.status = status;
    this.username = username;
    this.role = role;
  }
}
