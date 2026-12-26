import { isRecord } from '../util/guards';
import { HubError, type HubHttpClient } from './http';
import { bytesToBase64 } from './plugins';

/**
 * Themes and apps for the Linux 6.18 screen remotes (docs/REMOTE_PLUGINS.md, docs/API.md 7.7,
 * payload/source/http_api_remote_plugins.c). Admin only; installing an app also needs sign-in on.
 */
type RemotePluginsHttp = Pick<HubHttpClient, 'get' | 'post'>;

export type RemotePluginType = 'theme' | 'app';
export type ThemeSlot = 'now' | 'day' | 'night';

/** An upload goes as base64 in a JSON body, and the Hub's HTTP server takes 2 MB of body at most
 * (`HTTP_BODY_MAX_LARGE`): about 1.5 MB of package. 1 MB keeps a margin; a catalog package can have
 * up to 4 MB (`RF_PLUGIN_MAX_BYTES`). */
export const REMOTE_PLUGIN_MAX_BYTES = 1024 * 1024;

// The live list is a radio round trip to the remote; a command waits for the remote's answer.
const LIVE_TIMEOUT_MS = 15_000;
const CTRL_TIMEOUT_MS = 20_000;
const CATALOG_TIMEOUT_MS = 60_000;
// The Hub checks the package (unpacks it in RAM) before it answers.
const INSTALL_TIMEOUT_MS = 60_000;

export interface InstalledRemotePlugin {
  id: string;
  type: RemotePluginType;
  name?: string;
  version?: string;
  sha256?: string;
  installed_at?: number;
  permissions?: string[];
}

export interface OnRemotePlugin {
  id: string;
  type: RemotePluginType;
  version?: string;
  active?: boolean;
  day?: boolean;
  night?: boolean;
}

export interface RemotePluginsState {
  ok: boolean;
  slot: number;
  remote: {
    found: boolean;
    active: boolean;
    model?: string;
    remote_id?: string;
    plugin_api: number;
    theme_api: number;
    themes: boolean;
    apps: boolean;
    reason?: string;
  };
  installed: InstalledRemotePlugin[];
  /** With `live`: the remote's own list, null when it did not answer. */
  on_remote?: OnRemotePlugin[] | null;
  app?: { id: string; state: 'stopped' | 'running' | 'paused' | 'crashed' } | null;
  /** With `live`: the remote's room for plugins in KB; absent from older remote firmware. */
  space?: RemotePluginSpace;
}

/** docs/API.md, GET /api/remote-plugins: free space on the remote, in KB. */
export interface RemotePluginSpace {
  data_free_kb: number;
  data_keep_kb: number;
  tmp_free_kb: number;
  tmp_need_kb: number;
}

export interface RemotePluginProgress {
  ok: boolean;
  state: 'idle' | 'preparing' | 'sending' | 'installing' | 'done' | 'failed';
  slot?: number;
  id?: string;
  total_bytes?: number;
  sent_bytes?: number;
  remote_error?: number;
  error?: string;
  result?: {
    state: string;
    id: string;
    name: string;
    version: string;
    slot: number;
    error?: string;
  };
}

export interface RemoteCatalogEntry {
  id: string;
  type: RemotePluginType;
  name?: string;
  version: string;
  description?: string;
  author?: string;
  url: string;
  sha256: string;
  size?: number;
  preview?: string;
  icon?: string;
  permissions: string[];
  repository: string;
  verified: boolean;
}

/** The answer of an install: started, or an app's permissions to accept first. */
export type RemoteInstallReply =
  | {
      ok: true;
      status: 'started';
      id: string;
      name: string;
      type: RemotePluginType;
      version: string;
      expected_seconds?: number;
    }
  | {
      ok: false;
      status: 'needs_acceptance';
      id: string;
      permissions: string[];
      sensitive: string[];
    };

export function getRemotePlugins(
  http: RemotePluginsHttp,
  slot: number,
  live = false,
): Promise<RemotePluginsState> {
  return http.get<RemotePluginsState>(`/api/remote-plugins?slot=${slot}${live ? '&live=1' : ''}`, {
    timeoutMs: live ? LIVE_TIMEOUT_MS : undefined,
  });
}

export function getRemotePluginProgress(http: RemotePluginsHttp): Promise<RemotePluginProgress> {
  return http.get<RemotePluginProgress>('/api/remote-plugins/progress');
}

export async function getRemoteCatalog(
  http: RemotePluginsHttp,
  refresh = false,
): Promise<{ plugins: RemoteCatalogEntry[]; error?: string }> {
  const reply = await http.get<{ plugins?: unknown; error?: string }>(
    `/api/remote-plugins/catalog${refresh ? '?refresh=1' : ''}`,
    { timeoutMs: CATALOG_TIMEOUT_MS },
  );
  const list = Array.isArray(reply?.plugins) ? (reply.plugins as unknown[]) : [];
  return {
    plugins: list.filter(
      (e): e is RemoteCatalogEntry =>
        isRecord(e) && typeof e.id === 'string' && (e.type === 'theme' || e.type === 'app'),
    ),
    error: reply?.error,
  };
}

/**
 * The Hub answers 409 with `needs_acceptance` for an app that asks for permissions: the reply,
 * not an error, so the caller can show them and send again with `accept`.
 */
async function install(
  http: RemotePluginsHttp,
  body: Record<string, unknown>,
): Promise<RemoteInstallReply> {
  try {
    return await http.post<RemoteInstallReply>('/api/remote-plugins/install', body, {
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
  } catch (error) {
    if (
      error instanceof HubError &&
      error.status === 409 &&
      isRecord(error.data) &&
      error.data.status === 'needs_acceptance'
    )
      return error.data as unknown as RemoteInstallReply;
    throw error;
  }
}

export function installRemoteCatalogEntry(
  http: RemotePluginsHttp,
  slot: number,
  id: string,
  accept = false,
): Promise<RemoteInstallReply> {
  return install(http, { slot, catalog_id: id, accept_permissions: accept });
}

/** A package built locally: no published checksum, so a dev install. */
export function installRemoteArchive(
  http: RemotePluginsHttp,
  slot: number,
  archive: Uint8Array,
  accept = false,
): Promise<RemoteInstallReply> {
  return install(http, {
    slot,
    archive_base64: bytesToBase64(archive),
    dev: true,
    accept_permissions: accept,
  });
}

export function removeRemotePlugin(
  http: RemotePluginsHttp,
  slot: number,
  id: string,
): Promise<unknown> {
  return http.post('/api/remote-plugins/remove', { slot, id }, { timeoutMs: CTRL_TIMEOUT_MS });
}

export function setRemoteTheme(
  http: RemotePluginsHttp,
  slot: number,
  id: string,
  which: ThemeSlot,
): Promise<unknown> {
  return http.post(
    '/api/remote-plugins/theme',
    { slot, id, for: which },
    { timeoutMs: CTRL_TIMEOUT_MS },
  );
}

export function launchRemoteApp(
  http: RemotePluginsHttp,
  slot: number,
  id: string,
): Promise<unknown> {
  return http.post('/api/remote-plugins/launch', { slot, id }, { timeoutMs: CTRL_TIMEOUT_MS });
}

export function stopRemoteApp(http: RemotePluginsHttp, slot: number): Promise<unknown> {
  return http.post('/api/remote-plugins/stop', { slot }, { timeoutMs: CTRL_TIMEOUT_MS });
}

/** Percent of the radio transfer, 0..100. */
/** KB a plugin may take unpacked on the remote: free space less what an install keeps free. */
export function remotePluginRoomKb(space: RemotePluginSpace | undefined | null): number | null {
  if (!space || !space.data_free_kb) return null;
  return Math.max(0, space.data_free_kb - space.data_keep_kb);
}

/**
 * Whether a package of `bytes` (packed) surely does not fit: unpacked it is at least as large.
 * Unknown room or size says it may fit; the Hub and the remote check again.
 */
export function remotePluginTooLarge(
  space: RemotePluginSpace | undefined | null,
  bytes: number | undefined,
): boolean {
  const room = remotePluginRoomKb(space);
  if (room === null || !bytes) return false;
  if (Math.ceil(bytes / 1024) > room) return true;
  return !!space?.tmp_free_kb && Math.ceil(bytes / 1024) + space.tmp_need_kb > space.tmp_free_kb;
}

export function progressPercent(p: RemotePluginProgress | null): number {
  if (!p || !p.total_bytes) return 0;
  return Math.min(100, Math.round(((p.sent_bytes ?? 0) * 100) / p.total_bytes));
}
