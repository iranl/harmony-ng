/**
 * Sign-in to a Hub (docs/API.md 11.2, 11.3, 11.6).
 *
 * Two ways to keep a login, as the earlier clients do:
 * - `session` (the web UI the Hub serves): the 24 h session token of `POST /api/auth/token`.
 * - `token` (the apps): the password is used once, to make a personal access token named after
 *   the app and the device; the session is then ended and only the access token is kept, so the
 *   app stays signed in until somebody deletes that token (android-app/src/app_token.js).
 *
 * A Hub that lets only admins make tokens (`403`) keeps the session token instead.
 */
import { isRecord } from '../util/guards';
import { HubError, type HubHttpClient } from './http';

export type LoginKind = 'token' | 'session';

/** What is kept for one Hub. Never the password. */
export interface StoredLogin {
  token: string;
  /** Id of the personal access token (`tok_...`), to delete it at sign-out; null for a session. */
  tokenId: string | null;
  username: string;
  role: string;
}

export type SignInResult = { authOff: true; username: string } | ({ authOff: false } & StoredLogin);

export type SignInErrorReason = 'invalid' | 'locked' | 'unreachable' | 'failed';

export class SignInError extends Error {
  constructor(
    readonly reason: SignInErrorReason,
    message: string,
    /** Seconds to wait, for `locked`. */
    readonly retryAfter: number | null = null,
  ) {
    super(message);
    this.name = 'SignInError';
  }
}

const TOKEN_NAME_MAX_BYTES = 63;
const encoder = new TextEncoder();

/** `Harmony-NG app (<device>, <date>)`, at most 63 bytes (the Hub's limit), cut between characters. */
export function appTokenName(device: string, now = new Date()): string {
  const date = now.toISOString().slice(0, 10);
  const fixed = `Harmony-NG app (, ${date})`;
  let room = TOKEN_NAME_MAX_BYTES - encoder.encode(fixed).length;
  let cut = '';
  for (const ch of device.trim()) {
    const size = encoder.encode(ch).length;
    if (size > room) break;
    cut += ch;
    room -= size;
  }
  cut = cut.trim();
  return `Harmony-NG app (${cut ? `${cut}, ` : ''}${date})`;
}

function bearer(token: string): Record<string, string> {
  return { Authorization: `Bearer ${token}` };
}

function str(value: unknown): string | null {
  return typeof value === 'string' && value.length > 0 ? value : null;
}

function toSignInError(error: unknown): SignInError {
  if (error instanceof SignInError) return error;
  if (error instanceof HubError) {
    if (error.kind === 'unauthorized') return new SignInError('invalid', error.message);
    if (error.status === 429) {
      const wait = isRecord(error.data) ? Number(error.data.retry_after) : NaN;
      return new SignInError('locked', error.message, Number.isFinite(wait) ? wait : null);
    }
    if (error.kind === 'network' || error.kind === 'timeout') {
      return new SignInError('unreachable', error.message);
    }
    return new SignInError('failed', error.message);
  }
  return new SignInError('failed', error instanceof Error ? error.message : String(error));
}

export interface SignInOptions {
  username: string;
  password: string;
  kind: LoginKind;
  /** Name of the access token for `kind: 'token'`; see {@link appTokenName}. */
  tokenName?: string;
}

/**
 * Signs in on the client's Hub. The client's own token is not used or changed: the caller keeps
 * the result and calls `setToken`.
 */
export async function signIn(http: HubHttpClient, options: SignInOptions): Promise<SignInResult> {
  try {
    // Authentication off: nothing to keep. Asked first, because older firmware would make a
    // standing admin token while authentication is off.
    const me = await http
      .get<unknown>('/api/auth/me', { auth: false, timeoutMs: 6000 })
      .catch((error: unknown) => {
        if (error instanceof HubError && error.kind === 'unauthorized') return null;
        throw error;
      });
    if (isRecord(me) && me.auth_enabled === false) {
      return { authOff: true, username: options.username };
    }

    const login = await http.post<unknown>(
      '/api/auth/token',
      { username: options.username, password: options.password },
      { auth: false, timeoutMs: 8000 },
    );
    const session = isRecord(login) ? str(login.access_token) : null;
    if (!isRecord(login) || !session) throw new SignInError('failed', 'The Hub sent no token');
    const username = str(login.username) ?? options.username;
    const role = str(login.role) ?? 'user';

    if (options.kind === 'session') {
      return { authOff: false, token: session, tokenId: null, username, role };
    }

    let keepSession = false;
    try {
      const made = await http.post<unknown>(
        '/api/auth/tokens',
        { name: options.tokenName ?? appTokenName(''), role },
        { auth: false, headers: bearer(session), timeoutMs: 8000 },
      );
      const token = isRecord(made) ? str(made.token) : null;
      if (!isRecord(made) || !token) throw new SignInError('failed', 'The Hub sent no token');
      return {
        authOff: false,
        token,
        tokenId: str(made.id),
        username,
        role: str(made.role) ?? role,
      };
    } catch (error) {
      if (error instanceof HubError && error.status === 403) {
        // Only admins may make tokens on this Hub: keep the session (it ends after a day).
        keepSession = true;
        return { authOff: false, token: session, tokenId: null, username, role };
      }
      if (
        error instanceof HubError &&
        error.status === 409 &&
        /authentication/i.test(error.message)
      ) {
        return { authOff: true, username };
      }
      throw error;
    } finally {
      if (!keepSession) {
        // The session was only needed to make the token.
        await http
          .post('/api/auth/logout', undefined, {
            auth: false,
            headers: bearer(session),
            timeoutMs: 4000,
          })
          .catch(() => undefined);
      }
    }
  } catch (error) {
    throw toSignInError(error);
  }
}

/**
 * Ends a login on the Hub: deletes its access token, or ends its session. Resolves true when the
 * Hub no longer holds it (also when it was already gone), false when the Hub could not be asked.
 */
export async function revokeLogin(http: HubHttpClient, login: StoredLogin): Promise<boolean> {
  try {
    if (login.tokenId) {
      await http.request(`/api/auth/tokens?id=${encodeURIComponent(login.tokenId)}`, {
        method: 'DELETE',
        auth: false,
        headers: bearer(login.token),
        timeoutMs: 4000,
      });
    } else {
      await http.post('/api/auth/logout', undefined, {
        auth: false,
        headers: bearer(login.token),
        timeoutMs: 4000,
      });
    }
    return true;
  } catch (error) {
    // 401: the token no longer works; 404: already deleted.
    return error instanceof HubError && (error.kind === 'unauthorized' || error.status === 404);
  }
}

/** Parses a kept login; anything else (old format, edited by hand) counts as none. */
export function parseStoredLogin(raw: string | null): StoredLogin | null {
  if (!raw) return null;
  try {
    const value: unknown = JSON.parse(raw);
    if (!isRecord(value)) return null;
    const token = str(value.token);
    const username = str(value.username);
    if (!token || !username) return null;
    return {
      token,
      tokenId: str(value.tokenId),
      username,
      role: str(value.role) ?? 'user',
    };
  } catch {
    return null;
  }
}

/** Where logins are kept, one per Hub key. The apps use the system keychain. */
export interface CredentialStore {
  load(hubKey: string): Promise<StoredLogin | null>;
  save(hubKey: string, login: StoredLogin): Promise<void>;
  remove(hubKey: string): Promise<void>;
}

/** Synchronous key-value storage, as `KeyValueStorage` from storage.ts. */
interface SyncStorage {
  get(key: string): string | null;
  set(key: string, value: string): void;
  remove(key: string): void;
}

/** Keeps logins in the UI's own storage (`auth.<hubKey>`). */
export class StorageCredentialStore implements CredentialStore {
  constructor(private readonly storage: SyncStorage) {}

  load(hubKey: string): Promise<StoredLogin | null> {
    return Promise.resolve(parseStoredLogin(this.storage.get(`auth.${hubKey}`)));
  }

  save(hubKey: string, login: StoredLogin): Promise<void> {
    this.storage.set(`auth.${hubKey}`, JSON.stringify(login));
    return Promise.resolve();
  }

  remove(hubKey: string): Promise<void> {
    this.storage.remove(`auth.${hubKey}`);
    return Promise.resolve();
  }
}
