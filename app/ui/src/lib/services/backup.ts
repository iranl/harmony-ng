import { isRecord } from '../util/guards';
import type { HubHttpClient } from './http';
import type { BackupSecret, ImportResponse } from './types';

/**
 * Backup and restore (docs/API.md 9, payload/source/http_api_backup.c): `GET /export/<target>`
 * and `POST /import`, the checks the Hub makes before it writes anything, and the comparison of
 * what it stored with the file that was sent.
 *
 * The Hub id has no target of its own (`/export/hub_id` is a 404 and `hub_id` is no import
 * target, docs/UI_INVENTORY.md section 22): it is a section of the full backup only.
 */
type BackupHttp = Pick<HubHttpClient, 'get' | 'post'>;

// The Hub holds the whole configuration in memory several times over while it reads or writes a
// backup; the legacy clients give it 30 s.
const BACKUP_TIMEOUT_MS = 30_000;

export type BackupTarget =
  | 'bundle'
  | 'activities'
  | 'devices'
  | 'mqtt'
  | 'wifi'
  | 'network'
  | 'bluetooth'
  | 'bt_remote_map'
  | 'auth';

/** How a section is checked and compared: the rules of `import_prepare()` on the Hub. */
type SectionKind = 'list' | 'object' | 'text' | 'slot_table' | 'keys';

export interface BackupTargetInfo {
  readonly id: BackupTarget;
  /** The name the Hub gives the download, by which a picked file is recognised. */
  readonly file: string;
  readonly kind: SectionKind | 'bundle';
  /** Restoring it can cut the Hub off the network this app reaches it on. */
  readonly network?: boolean;
  /** Restoring it replaces the accounts: the Hub ends every session. */
  readonly endsSessions?: boolean;
  /** Its passwords and keys: left out unless asked for, or all the file is about. */
  readonly secrets?: 'optional' | 'always';
}

/** The backups the legacy UI offers (docs/UI_INVENTORY.md 14.01), in its order. */
export const backupTargets: readonly BackupTargetInfo[] = [
  {
    id: 'bundle',
    file: 'harmony_backup_bundle.json',
    kind: 'bundle',
    endsSessions: true,
    secrets: 'optional',
  },
  { id: 'activities', file: 'activities.json', kind: 'list' },
  { id: 'devices', file: 'devices.json', kind: 'list', secrets: 'optional' },
  { id: 'mqtt', file: 'mqtt.json', kind: 'object', secrets: 'optional' },
  { id: 'wifi', file: 'wpa_supplicant.conf', kind: 'text', network: true, secrets: 'always' },
  { id: 'network', file: 'ethernet.conf', kind: 'text', network: true },
  { id: 'bluetooth', file: 'bt-devices.json', kind: 'object' },
  { id: 'bt_remote_map', file: 'bt_remote_map.json', kind: 'object' },
  { id: 'auth', file: 'webui_auth.conf', kind: 'text', endsSessions: true, secrets: 'always' },
];

export function backupTarget(id: BackupTarget): BackupTargetInfo {
  return backupTargets.find((target) => target.id === id) ?? backupTargets[0];
}

/** Every section a full backup may hold, as the Hub restores it (`b_files` and `btstack_keys`). */
const bundleSections: Readonly<Record<string, SectionKind>> = {
  devices: 'list',
  activities: 'list',
  settings: 'object',
  mqtt: 'object',
  network: 'text',
  wifi: 'text',
  bluetooth: 'object',
  bt_remote_map: 'object',
  remote_slot1_map: 'object',
  remote_slot2_map: 'object',
  remote_slot3_map: 'object',
  remote_slot4_map: 'object',
  remote_slot5_map: 'object',
  remote_slot6_map: 'object',
  rf_slot_map: 'slot_table',
  ui_remote_layout: 'object',
  auth: 'text',
  users: 'object',
  hub_id: 'text',
  bt_host_profiles: 'text',
  ha_icons: 'object',
  btstack_keys: 'keys',
};

/** Skipped in a full backup unless the restore asks for them (`restore_network`). */
export function isNetworkSection(key: string): boolean {
  return key === 'network' || key === 'wifi';
}

// What the Hub stores for these is not what was sent: old Bluetooth files are folded into the
// devices, and the accounts are loaded and saved again in the Hub's own form.
const rewrittenSections = new Set(['bluetooth', 'auth', 'users']);

/**
 * Downloads one backup: a parsed JSON value, or the text of a text file. The Hub leaves the
 * passwords and keys out of `secrets: 'optional'` targets unless `includeSecrets` asks for them.
 */
export function exportBackup(
  http: BackupHttp,
  target: BackupTarget,
  includeSecrets = false,
): Promise<unknown> {
  return http.get<unknown>(`/export/${target}${includeSecrets ? '?secrets=1' : ''}`, {
    timeoutMs: BACKUP_TIMEOUT_MS,
  });
}

/** What a backup says it was downloaded without; null for one that holds everything. */
export function secretsLeftOut(value: unknown): BackupSecret[] | null {
  const list = isRecord(value) ? value.secrets_left_out : undefined;
  return Array.isArray(list)
    ? list.filter(
        (entry): entry is BackupSecret => isRecord(entry) && typeof entry.section === 'string',
      )
    : null;
}

/** The text of a downloaded backup's file. */
export function backupFileText(value: unknown): string {
  return typeof value === 'string' ? value : `${JSON.stringify(value, null, 2)}\n`;
}

/** Applies a checked backup; refused with 400 or 413 and nothing changed when a section is not valid. */
export function importBackup(
  http: BackupHttp,
  target: BackupTarget,
  payload: unknown,
  restoreNetwork: boolean,
): Promise<ImportResponse> {
  return http.post<ImportResponse>(
    '/import',
    { target, payload, restore_network: restoreNetwork },
    { timeoutMs: BACKUP_TIMEOUT_MS },
  );
}

/** The type of a picked file, from the name the Hub gave it or from a full backup's sections. */
export function targetOfFile(name: string, text: string): BackupTarget | null {
  const base = name.replace(/^.*[\\/]/, '').replace(/ \(\d+\)(?=\.)/, '');
  const byName = backupTargets.find((target) => target.file === base);
  if (byName) return byName.id;
  return isBundle(parseJson(text)) ? 'bundle' : null;
}

export type BackupProblem =
  | { reason: 'empty' }
  | { reason: 'not_json' }
  | { reason: 'json_for_text' }
  | { reason: 'bundle_for_section' }
  | { reason: 'not_bundle' }
  | { reason: 'no_items' }
  | { reason: 'invalid'; section: string };

/** A section of a checked file; `count` for the devices and activities lists. */
export interface BackupSection {
  readonly key: string;
  readonly count?: number;
}

export type BackupCheck =
  | {
      ok: true;
      payload: unknown;
      sections: BackupSection[];
      /** The passwords and keys the file was downloaded without; null when it holds everything. */
      leftOut: BackupSecret[] | null;
    }
  | { ok: false; problem: BackupProblem };

/**
 * Checks a file before anything is sent, as the Hub checks it (docs/API.md 9.2): a restore of
 * the wrong file or type stops here with the reason, and the sections it would replace are
 * listed for the confirmation.
 */
export function checkBackup(target: BackupTarget, text: string): BackupCheck {
  if (!text.trim()) return { ok: false, problem: { reason: 'empty' } };
  const info = backupTarget(target);
  const parsed = parseJson(text);

  if (info.kind === 'text') {
    // A JSON file is another backup's file: a text file is written as it is sent.
    if (isRecord(parsed)) return { ok: false, problem: { reason: 'json_for_text' } };
    return { ok: true, payload: text, sections: [{ key: target }], leftOut: null };
  }
  if (parsed === undefined) return { ok: false, problem: { reason: 'not_json' } };

  if (info.kind === 'bundle') {
    if (!isBundle(parsed)) return { ok: false, problem: { reason: 'not_bundle' } };
    const sections: BackupSection[] = [];
    for (const [key, value] of Object.entries(parsed)) {
      const kind = bundleSections[key];
      // An old backup's Hub id is a number cut to its first digits: the Hub skips it.
      if (!kind || (key === 'hub_id' && typeof value !== 'string')) continue;
      const section = checkSection(kind, key, value);
      if (section === null) return { ok: false, problem: { reason: 'invalid', section: key } };
      sections.push(section);
    }
    return { ok: true, payload: parsed, sections, leftOut: secretsLeftOut(parsed) };
  }

  if (isBundle(parsed)) return { ok: false, problem: { reason: 'bundle_for_section' } };
  const section = checkSection(info.kind, target, parsed);
  if (section === null) return { ok: false, problem: { reason: 'invalid', section: target } };
  // An empty list replaces every device or activity: no backup the Hub wrote looks like that.
  if (section.count === 0) return { ok: false, problem: { reason: 'no_items' } };
  return { ok: true, payload: parsed, sections: [section], leftOut: secretsLeftOut(parsed) };
}

export interface RestoreComparison {
  /** Stored as the file has them. */
  readonly matching: string[];
  /** Stored otherwise, or missing: the restore did not take them as sent. */
  readonly differing: string[];
  /** Left as they were: the network sections of a full backup without the network option. */
  readonly kept: string[];
  /** The Hub stores them in its own form, so the file cannot be compared with them. */
  readonly unchecked: string[];
}

/**
 * Compares what the Hub stores after a restore (a new export of the same target) with what was
 * sent. Devices and activities are compared by id, as the Hub adds fields to them and keeps its
 * Home Assistant devices; other JSON sections must hold every value of the file; text files must
 * be the same text.
 */
export function compareRestored(
  target: BackupTarget,
  sent: unknown,
  stored: unknown,
  restoreNetwork: boolean,
): RestoreComparison {
  const result: RestoreComparison = { matching: [], differing: [], kept: [], unchecked: [] };
  const sections: [string, SectionKind, unknown, unknown][] =
    target === 'bundle'
      ? Object.entries(isRecord(sent) ? sent : {}).flatMap(([key, value]) => {
          const kind = bundleSections[key];
          return kind ? [[key, kind, value, isRecord(stored) ? stored[key] : undefined]] : [];
        })
      : [[target, backupTarget(target).kind as SectionKind, withoutLeftOut(sent), stored]];

  for (const [key, kind, value, now] of sections) {
    if (target === 'bundle' && isNetworkSection(key) && !restoreNetwork) result.kept.push(key);
    // An empty list (an export that could not read the file) and an old numeric Hub id are skipped.
    else if (
      target === 'bundle' &&
      (isEmptyList(value) || (key === 'hub_id' && typeof value !== 'string'))
    )
      result.kept.push(key);
    else if (rewrittenSections.has(key)) result.unchecked.push(key);
    else (sameSection(kind, key, value, now) ? result.matching : result.differing).push(key);
  }
  return result;
}

/** The list of what was left out is the file's own: the Hub does not store it. */
function withoutLeftOut(value: unknown): unknown {
  if (!isObject(value)) return value;
  return Object.fromEntries(Object.entries(value).filter(([key]) => key !== 'secrets_left_out'));
}

function parseJson(text: string): unknown {
  try {
    return JSON.parse(text) as unknown;
  } catch {
    return undefined;
  }
}

/** A full backup always has these four (docs/API.md 9.1, `bundle`). */
function isBundle(value: unknown): value is Record<string, unknown> {
  return (
    isRecord(value) && ['devices', 'activities', 'settings', 'mqtt'].every((key) => key in value)
  );
}

function isObject(value: unknown): value is Record<string, unknown> {
  return isRecord(value) && !Array.isArray(value);
}

function isEmptyList(value: unknown): boolean {
  return Array.isArray(value) && value.length === 0;
}

/** A JSON section may also be sent as text that parses to it. */
function jsonValue(value: unknown): unknown {
  return typeof value === 'string' ? parseJson(value) : value;
}

function listItems(key: string, value: unknown): unknown[] | null {
  const parsed = jsonValue(value);
  if (isEmptyList(parsed)) return [];
  return isObject(parsed) && Array.isArray(parsed[key]) ? (parsed[key] as unknown[]) : null;
}

function slotTable(value: unknown): string | null {
  if (typeof value !== 'string') return null;
  const pipes = value.trim().split(/\s+/);
  const valid =
    pipes.length === 6 && new Set(pipes).size === 6 && pipes.every((pipe) => /^[1-6]$/.test(pipe));
  return valid ? pipes.join(' ') : null;
}

// The Hub refuses Bluetooth link keys that are not base64 or reach 200000 bytes.
function validKeys(value: unknown): boolean {
  if (typeof value !== 'string') return false;
  const base64 = value.replace(/\s/g, '');
  return (
    base64 === '' ||
    (/^[A-Za-z0-9+/]+={0,2}$/.test(base64) && Math.floor((base64.length * 3) / 4) < 200_000)
  );
}

function checkSection(kind: SectionKind, key: string, value: unknown): BackupSection | null {
  switch (kind) {
    case 'list': {
      const items = listItems(key, value);
      return items === null ? null : { key, count: items.length };
    }
    case 'object':
      return isObject(jsonValue(value)) ? { key } : null;
    case 'text':
      return typeof value === 'string' ? { key } : null;
    case 'slot_table':
      return slotTable(value) === null ? null : { key };
    case 'keys':
      return validKeys(value) ? { key } : null;
  }
}

function ids(items: unknown[]): string[] {
  return items.map((item) => (isRecord(item) ? String(item.id) : ''));
}

function sameText(value: unknown, now: unknown): boolean {
  const norm = (text: unknown) =>
    typeof text === 'string' ? text.replace(/\r\n/g, '\n').trim() : null;
  return norm(value) !== null && norm(value) === norm(now);
}

/** Every value of `sent` is in `stored`: the Hub may add fields, never change or drop one. */
function contains(sent: unknown, stored: unknown): boolean {
  if (Array.isArray(sent)) {
    return (
      Array.isArray(stored) &&
      stored.length === sent.length &&
      sent.every((item, index) => contains(item, stored[index]))
    );
  }
  if (isRecord(sent)) {
    return (
      isObject(stored) && Object.entries(sent).every(([key, value]) => contains(value, stored[key]))
    );
  }
  return Object.is(sent, stored);
}

function sameSection(kind: SectionKind, key: string, value: unknown, now: unknown): boolean {
  switch (kind) {
    case 'list': {
      const sent = listItems(key, value);
      const stored = listItems(key, now);
      if (sent === null || stored === null) return false;
      const storedIds = new Set(ids(stored));
      return ids(sent).every((id) => storedIds.has(id));
    }
    case 'object':
      return contains(jsonValue(value), jsonValue(now));
    case 'text':
      return sameText(value, now);
    case 'slot_table':
      return slotTable(value) !== null && slotTable(value) === slotTable(now);
    case 'keys':
      return (
        typeof value === 'string' &&
        typeof now === 'string' &&
        value.replace(/\s/g, '') === now.replace(/\s/g, '')
      );
  }
}
