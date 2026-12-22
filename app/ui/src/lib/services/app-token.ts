/**
 * The app's login on a saved Hub (docs/UI_INVENTORY.md 17.04, docs/API.md 11.3): the password is
 * used once to make a personal access token for the account, and only that token is kept, never
 * the password. Removing the Hub, or signing out of it, deletes the token on the Hub. The Hub that
 * serves the page keeps a 24 h session instead (session.svelte.ts).
 *
 * Every request carries its own credential (`auth: false`), so the client's token is neither sent
 * nor changed: the same calls work on the app's client and on one made for another Hub.
 */
import { createAccessToken, revokeAccessToken, type AccessHttp } from './access';
import { HubError, normalizeBearerToken } from './http';
import type { AuthMe, AuthToken, UserRole } from './types';

/** A login kept for a Hub. No `tokenId`: a session token, ended with a logout. */
export interface HubLogin {
  readonly token: string;
  readonly tokenId: string | null;
  readonly username: string;
  readonly role: UserRole;
}

const PLATFORMS: readonly [RegExp, string][] = [
  [/Android/, 'Android'],
  [/iPhone|iPad|iPod/, 'iOS'],
  [/Mac OS X|Macintosh/, 'macOS'],
  [/Windows/, 'Windows'],
  [/Linux|CrOS/, 'Linux'],
];

/**
 * "Harmony-NG app (macOS, 2026-12-13)": an admin tells this app's logins apart in the token
 * list, as the Android app's "Android app (<phone>, <date>)". Well within the Hub's 63 bytes.
 */
export function appTokenName(userAgent: string, now: Date): string {
  const platform = PLATFORMS.find(([pattern]) => pattern.test(userAgent))?.[1];
  const date = now.toISOString().slice(0, 10);
  return `Harmony-NG app (${platform ? `${platform}, ${date}` : date})`;
}

const bearer = (token: string) => ({
  auth: false,
  headers: { Authorization: normalizeBearerToken(token) },
});

/** `POST /api/auth/token`: a session for this name and password. */
function openSession(http: AccessHttp, username: string, password: string): Promise<AuthToken> {
  return http.post<AuthToken>('/api/auth/token', { username, password }, { auth: false });
}

/**
 * Signs in once and trades the session for an access token of the account's role. Null when
 * sign-in is off on the Hub (any name and password then give a session: there is nothing to keep).
 * Rejects with the `HubError` of the step that failed: `unauthorized` for a wrong password.
 */
export async function createAppLogin(
  http: AccessHttp,
  username: string,
  password: string,
  name = appTokenName(globalThis.navigator?.userAgent ?? '', new Date()),
): Promise<HubLogin | null> {
  const session = await openSession(http, username, password);
  try {
    // Asked rather than read from a refused token: a 409 also means the Hub has too many tokens.
    const me = await http.get<AuthMe>('/api/auth/me', bearer(session.access_token));
    if (!me.auth_enabled) return null;
    const made = await createAccessToken(http, name, session.role, bearer(session.access_token));
    return { token: made.token, tokenId: made.id, username: session.username, role: made.role };
  } finally {
    // The session was only needed to make the token.
    await endLogin(http, { token: session.access_token, tokenId: null });
  }
}

/**
 * Ends a login on the Hub: deletes its access token, or logs a session out. True when it is gone,
 * also when the Hub no longer knew it (`404`, or `401` for a token deleted with its account);
 * false when the Hub could not be reached or refused, the caller forgets the login anyway.
 */
export async function endLogin(
  http: AccessHttp,
  login: Pick<HubLogin, 'token' | 'tokenId'>,
): Promise<boolean> {
  try {
    if (login.tokenId === null) {
      await http.post('/api/auth/logout', undefined, bearer(login.token));
    } else {
      await revokeAccessToken(http, login.tokenId, bearer(login.token));
    }
    return true;
  } catch (error) {
    return error instanceof HubError && (error.status === 404 || error.status === 401);
  }
}

/**
 * The Hub form's Test: whether the Hub accepts this name and password. Signs in and out again,
 * keeps nothing. Rejects as {@link createAppLogin}.
 */
export async function checkLogin(
  http: AccessHttp,
  username: string,
  password: string,
): Promise<void> {
  const session = await openSession(http, username, password);
  await endLogin(http, { token: session.access_token, tokenId: null });
}
