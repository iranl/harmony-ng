import { isRecord } from '../util/guards';
import type { HubHttpClient } from './http';

/**
 * Encrypted backups to a secret GitHub gist (docs/API.md 9.3, payload/source/backup_gist*.c).
 * The Hub keeps the token and the passphrase and never sends them back; it seals each backup
 * with the passphrase (PBKDF2-HMAC-SHA256, AES-256-GCM) before it leaves. It opens an encrypted
 * file again for a restore: the web app is served over plain HTTP, where browsers offer no
 * WebCrypto.
 */
type GistHttp = Pick<HubHttpClient, 'get' | 'post'>;

/** Checking a token asks GitHub; opening a backup derives its key (seconds on the Hub). */
const GIST_TIMEOUT_MS = 90_000;

export interface GistFile {
  readonly name: string;
  readonly manual: boolean;
  /** Unix seconds */
  readonly time: number;
  readonly size: number;
  readonly label?: string;
}

export interface GistStatus {
  readonly enabled: boolean;
  readonly schedule: 'daily' | 'weekly';
  readonly has_token: boolean;
  readonly has_passphrase: boolean;
  readonly owner: string;
  readonly gist_id: string;
  readonly html_url: string;
  readonly auto_keep: number;
  readonly manual_max: number;
  readonly manual_count: number;
  readonly running: boolean;
  readonly last_try: number;
  readonly last_ok: number;
  readonly last_error: string;
  readonly next_auto: number;
  readonly files: readonly GistFile[];
}

export interface GistSettings {
  enabled?: boolean;
  schedule?: 'daily' | 'weekly';
  token?: string;
  passphrase?: string;
  /** Forgets the token, the passphrase and the list (the gist stays on GitHub). */
  forget?: boolean;
}

export const GIST_PASSPHRASE_MIN = 8;

export function getGistStatus(http: GistHttp): Promise<GistStatus> {
  return http.get<GistStatus>('/api/backup/gist');
}

export function saveGistSettings(http: GistHttp, settings: GistSettings): Promise<GistStatus> {
  return http.post<GistStatus>('/api/backup/gist', settings, { timeoutMs: GIST_TIMEOUT_MS });
}

/** A manual backup; it runs on the Hub, the status says when it is done. */
export async function runGistBackup(http: GistHttp, label: string): Promise<void> {
  await http.post('/api/backup/gist/run', label.trim() ? { label: label.trim() } : {});
}

export async function deleteGistBackup(http: GistHttp, name: string): Promise<void> {
  await http.post('/api/backup/gist/delete', { name }, { timeoutMs: GIST_TIMEOUT_MS });
}

/** The bundle of one gist backup, opened by the Hub (passphrase: one other than the stored one). */
export async function restoreGistBackup(
  http: GistHttp,
  name: string,
  passphrase?: string,
): Promise<unknown> {
  const answer = await http.post<{ bundle: unknown }>(
    '/api/backup/gist/restore',
    passphrase ? { name, passphrase } : { name },
    { timeoutMs: GIST_TIMEOUT_MS },
  );
  return answer.bundle;
}

/** True for the envelope of an encrypted backup (a downloaded gist file). */
export function isEncryptedBackup(value: unknown): value is Record<string, unknown> {
  return isRecord(value) && value.format === 'harmony-ng-backup' && typeof value.data === 'string';
}

/** The envelope in text, or null when the text is something else. */
export function encryptedBackupOf(text: string): Record<string, unknown> | null {
  const trimmed = text.trim();
  if (!trimmed.startsWith('{') || !trimmed.includes('harmony-ng-backup')) return null;
  try {
    const value: unknown = JSON.parse(trimmed);
    return isEncryptedBackup(value) ? value : null;
  } catch {
    return null;
  }
}

/** An encrypted backup opened by the Hub with its passphrase: the bundle inside. */
export async function decryptBackup(
  http: GistHttp,
  file: Record<string, unknown>,
  passphrase: string,
): Promise<unknown> {
  const answer = await http.post<{ bundle: unknown }>(
    '/api/backup/decrypt',
    { file, passphrase },
    { timeoutMs: GIST_TIMEOUT_MS },
  );
  return answer.bundle;
}
