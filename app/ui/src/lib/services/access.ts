/**
 * Accounts, the sign-in switch, personal access tokens and the Hub's SSH keys (docs/API.md 11.1,
 * 11.3, 11.6, 11.8).
 * Each call rejects with the client's `HubError`; its message is the Hub's own reason.
 */
import type { HubHttpClient, HubRequestOptions } from './http';
import type {
  AccessToken,
  CreatedAccessToken,
  HubAccount,
  HubAccounts,
  OidcConfig,
  OidcConfigChange,
  SignInSwitchReply,
  SshKey,
  SshKeyList,
  UserRole,
} from './types';

export type AccessHttp = Pick<HubHttpClient, 'get' | 'post' | 'request'>;

/** Requests made with a credential of their own instead of the client's. */
type CallOptions = Pick<HubRequestOptions, 'auth' | 'headers'>;

/** `GET /api/users`. */
export function getAccounts(http: AccessHttp): Promise<HubAccounts> {
  return http.get<HubAccounts>('/api/users');
}

/**
 * `POST /api/users`: creates an account (a password is required) or changes its role; a change
 * without a password keeps it. A new role or password ends the account's sessions.
 */
export async function saveAccount(
  http: AccessHttp,
  account: HubAccount & { password?: string },
): Promise<void> {
  await http.post('/api/users', account);
}

/** `GET /api/auth/oidc/config` (docs/API.md 11.7): admin only, never the client secret. */
export function getOidcConfig(http: AccessHttp): Promise<OidcConfig> {
  return http.get<OidcConfig>('/api/auth/oidc/config');
}

/**
 * `POST /api/auth/oidc/config` (the Hub takes PUT and POST): `400` names a wrong field. A change
 * ends the single sign-on sessions.
 */
export async function saveOidcConfig(http: AccessHttp, change: OidcConfigChange): Promise<void> {
  await http.post('/api/auth/oidc/config', change);
}

/** `DELETE /api/users`: also deletes the account's tokens and ends its sessions. */
export async function deleteAccount(http: AccessHttp, username: string): Promise<void> {
  await http.request(`/api/users?username=${encodeURIComponent(username)}`, { method: 'DELETE' });
}

export interface SignInChange {
  /** Left out: the switch stays as it is. */
  enabled?: boolean;
  /** The administrator account's name: renames it, or names the one created. */
  username?: string;
  /** Its new password; required to rename it, or to turn sign-in on with no admin yet. */
  password?: string;
}

/**
 * `POST /api/system-action` `auth`: the administrator account and the sign-in switch in one
 * request. Turning sign-in on or off ends every session, this device's included.
 */
export function setSignIn(http: AccessHttp, change: SignInChange): Promise<SignInSwitchReply> {
  return http.post<SignInSwitchReply>('/api/system-action', {
    action: 'auth',
    authEnabled: change.enabled,
    authUsername: change.username,
    authPassword: change.password,
  });
}

/** `GET /api/auth/tokens`: every token for an admin, the account's own for a `user`. */
export async function getAccessTokens(http: AccessHttp): Promise<AccessToken[]> {
  return (await http.get<{ tokens: AccessToken[] }>('/api/auth/tokens')).tokens;
}

/** `POST /api/auth/tokens`: the answer is the only time the token itself is shown. */
export function createAccessToken(
  http: AccessHttp,
  name: string,
  role: UserRole,
  options: CallOptions = {},
): Promise<CreatedAccessToken> {
  return http.post<CreatedAccessToken>('/api/auth/tokens', { name, role }, options);
}

/** `DELETE /api/auth/tokens`: `404` for a token already gone. */
export async function revokeAccessToken(
  http: AccessHttp,
  id: string,
  options: CallOptions = {},
): Promise<void> {
  await http.request(`/api/auth/tokens?id=${encodeURIComponent(id)}`, {
    ...options,
    method: 'DELETE',
  });
}

/** `GET /api/ssh-keys`: the keys that may log in to the Hub over SSH as root (admin only). */
export function getSshKeys(http: AccessHttp): Promise<SshKeyList> {
  return http.get<SshKeyList>('/api/ssh-keys');
}

/**
 * `POST /api/ssh-keys`: adds one public key line (`400` says what is wrong with it, `409` for a key
 * already there or a full list). Needs sign-in on.
 */
export async function addSshKey(http: AccessHttp, key: string): Promise<SshKey> {
  return (await http.post<{ key: SshKey }>('/api/ssh-keys', { key })).key;
}

/** `DELETE /api/ssh-keys`: `409` for the last key, or the last Ed25519 key. Needs sign-in on. */
export async function removeSshKey(http: AccessHttp, fingerprint: string): Promise<void> {
  await http.request(`/api/ssh-keys?fingerprint=${encodeURIComponent(fingerprint)}`, {
    method: 'DELETE',
  });
}
