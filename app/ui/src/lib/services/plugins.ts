import { isRecord } from '../util/guards';
import { HubError, type HubHttpClient } from './http';
import type {
  DeviceCommand,
  InstalledPlugin,
  MacroStep,
  MarketplacePlugin,
  PluginDeviceDefinition,
  PluginPairing,
  PluginList,
  PluginPairStatus,
  PluginSetup,
  PluginSetupReply,
  PluginSetupSchema,
} from './types';

/**
 * The Hub's plugins (docs/PLUGINS.md, payload/source/http_api_plugins.c): the installed ones and
 * their lifecycle, the marketplace of the configured repositories, installs and pairing. Every
 * route needs the admin role; install, pull and repository changes also need sign-in to be on.
 */
type PluginsHttp = Pick<HubHttpClient, 'get' | 'post'>;

// An install or a pull waits for the Hub's download and unpacking: the legacy clients give it
// 130 s. The marketplace waits for the Hub to fetch every repository's catalog.
const INSTALL_TIMEOUT_MS = 130_000;
const MARKETPLACE_TIMEOUT_MS = 60_000;
// The Hub waits up to 15 s for the plugin's first answer to a pairing step.
const PAIR_TIMEOUT_MS = 20_000;

/** The Hub refuses an uploaded archive over 1 MB (`PLUGIN_UPLOAD_MAX_BYTES`). */
export const PLUGIN_ARCHIVE_MAX_BYTES = 1024 * 1024;

export type PluginAction = 'start' | 'stop' | 'restart' | 'enable' | 'disable';

/** The Hub's plugins (docs/PLUGINS.md); admin only. */
export function getPlugins(http: Pick<HubHttpClient, 'get'>): Promise<PluginList> {
  return http.get<PluginList>('/api/plugins');
}

export function pluginAction(
  http: PluginsHttp,
  id: string,
  action: PluginAction,
): Promise<unknown> {
  return http.post('/api/plugins/action', { id, action });
}

/** Refused (400, the Hub's message names the device) while a device uses the plugin. */
export function uninstallPlugin(http: PluginsHttp, id: string): Promise<unknown> {
  return http.post('/api/plugins/uninstall', { id });
}

/** Installs the plugin again from the repository it came from, or from its dev URL. */
export function pullPlugin(http: PluginsHttp, id: string): Promise<unknown> {
  return http.post('/api/plugins/pull', { id }, { timeoutMs: INSTALL_TIMEOUT_MS });
}

/** The catalog the Hub downloads from the internet: called only when the user asks for it. */
export async function getMarketplace(
  http: PluginsHttp,
  refresh = false,
): Promise<MarketplacePlugin[]> {
  const reply = await http.get<{ marketplace?: unknown }>(
    `/api/plugins/marketplace${refresh ? '?refresh=1' : ''}`,
    { timeoutMs: MARKETPLACE_TIMEOUT_MS },
  );
  const list = Array.isArray(reply?.marketplace) ? (reply.marketplace as unknown[]) : [];
  // A malformed entry of one repository must not take the whole catalog down.
  return list.filter(
    (entry): entry is MarketplacePlugin => isRecord(entry) && typeof entry.id === 'string',
  );
}

export async function getRepositories(http: PluginsHttp): Promise<string[]> {
  return (
    (await http.get<{ repositories?: string[] }>('/api/plugins/repositories')).repositories ?? []
  );
}

/** Adds or removes a repository's `repository.json` URL; resolves with the new list. */
export async function changeRepository(
  http: PluginsHttp,
  action: 'add' | 'remove',
  url: string,
): Promise<string[]> {
  const reply = await http.post<{ repositories?: string[] }>('/api/plugins/repositories', {
    action,
    url,
  });
  return reply.repositories ?? [];
}

/** A development plugin from the raw files at `url` (docs/PLUGINS.md, Packaging & Testing). */
export function installDevUrl(http: PluginsHttp, url: string): Promise<unknown> {
  return http.post('/api/plugins/install', { url, dev: true }, { timeoutMs: INSTALL_TIMEOUT_MS });
}

/**
 * A `.tar.gz` built locally: no published checksum, so a dev install, or with the catalog's
 * SHA-256, which the Hub checks.
 */
export function installArchive(
  http: PluginsHttp,
  archive: Uint8Array,
  sha256?: string,
): Promise<unknown> {
  return http.post(
    '/api/plugins/install',
    sha256
      ? { archive_base64: bytesToBase64(archive), sha256 }
      : { archive_base64: bytesToBase64(archive), dev: true },
    { timeoutMs: INSTALL_TIMEOUT_MS },
  );
}

/**
 * A repository or download address the Hub takes: `http://` or `https://` with plain characters
 * only (docs/PLUGINS.md, Checksums and URLs).
 */
export function isPluginUrl(url: string): boolean {
  return /^https?:\/\/[A-Za-z0-9\-._~:/?#@&+,=%]+$/.test(url);
}

export function isPluginArchiveName(name: string): boolean {
  return /\.(tar\.gz|tgz)$/i.test(name);
}

/** How a marketplace install reached the Hub. */
export type InstallRoute = 'hub' | 'browser';

/**
 * Installs a marketplace entry. The Hub downloads it; only when it cannot (502: no route to the
 * host) and the catalog gives the archive's SHA-256 does the browser download it and upload it
 * with that checksum, which the Hub checks. A refusal (checksum, sign-in, space) or a timeout
 * (the Hub may still be installing) is never retried from the browser (docs/PLUGINS.md,
 * Dual-Path Resilience). The browser download needs a host that allows cross-origin reads.
 */
export async function installFromMarketplace(
  http: PluginsHttp,
  entry: Pick<MarketplacePlugin, 'download_url' | 'sha256'>,
  download: typeof fetch = (input, init) => globalThis.fetch(input, init),
): Promise<InstallRoute> {
  const url = entry.download_url ?? '';
  const sha256 = entry.sha256 || undefined;
  try {
    await http.post('/api/plugins/install', { url, sha256 }, { timeoutMs: INSTALL_TIMEOUT_MS });
    return 'hub';
  } catch (error) {
    if (!(error instanceof HubError && error.status === 502 && sha256)) throw error;
  }
  const response = await download(url);
  if (!response.ok)
    throw new Error(`The browser could not download it either: HTTP ${response.status}`);
  await installArchive(http, new Uint8Array(await response.arrayBuffer()), sha256);
  return 'browser';
}

export function bytesToBase64(bytes: Uint8Array): string {
  // In slices: one String.fromCharCode call per byte of a 1 MB archive overflows the stack.
  let binary = '';
  for (let start = 0; start < bytes.length; start += 0x8000) {
    binary += String.fromCharCode(...bytes.subarray(start, start + 0x8000));
  }
  return btoa(binary);
}

/** Dotted release numbers compared part by part (`1.10.0` after `1.9.2`); a leading `v` is ignored. */
export function compareVersions(a: string, b: string): number {
  const parts = (version: string) =>
    version
      .replace(/^v/, '')
      .split('.')
      .map((part) => Number.parseInt(part, 10) || 0);
  const left = parts(a);
  const right = parts(b);
  for (let index = 0; index < Math.max(left.length, right.length); index += 1) {
    const difference = (left[index] ?? 0) - (right[index] ?? 0);
    if (difference !== 0) return Math.sign(difference);
  }
  return 0;
}

export type MarketplaceOffer =
  | { kind: 'install' }
  | { kind: 'update'; version: string }
  | { kind: 'installed' }
  | { kind: 'incompatible'; version: string; reason: string };

/**
 * What the marketplace offers for an entry, as the legacy UI decides it: an update only for a
 * newer release, or for the same release built for this Hub when the installed build is not
 * (`compatible: false`); an entry this Harmony-NG cannot run says which version it needs.
 */
export function marketplaceOffer(
  entry: MarketplacePlugin,
  installed: InstalledPlugin | undefined,
): MarketplaceOffer {
  const version = entry.version ?? '';
  const update =
    installed !== undefined &&
    version !== '' &&
    (compareVersions(installed.version, version) < 0 ||
      (installed.compatible === false && entry.compatible !== false));
  if (installed && !update) return { kind: 'installed' };
  if (entry.compatible === false) {
    return {
      kind: 'incompatible',
      version: (entry.min_harmony_version ?? '').replace(/^v/, ''),
      reason: entry.incompatible_reason ?? '',
    };
  }
  return update ? { kind: 'update', version } : { kind: 'install' };
}

export type PluginState = 'running' | 'stopped' | 'disabled' | 'incompatible';

export function pluginState(plugin: InstalledPlugin): PluginState {
  if (plugin.running) return 'running';
  // Built for another system: the Hub does not start it until it is updated.
  if (plugin.compatible === false) return 'incompatible';
  return plugin.enabled ? 'stopped' : 'disabled';
}

/** The plugin's pairing, when it pairs with its device (a TV's PIN, a prompt on its screen). */
export function pluginPairing(plugin: InstalledPlugin): PluginPairing | null {
  const pairing = plugin.manifest?.pairing;
  return pairing?.supported ? pairing : null;
}

export type PairRequest =
  | { action: 'start'; host?: string; port?: number }
  | { action: 'pin'; host?: string; port?: number; pin: string }
  | { action: 'status' };

/**
 * One pairing step. The Hub answers a refusal of the plugin with 400 and the plugin's status:
 * that status is the answer, so its message reaches the user.
 */
export async function pairPlugin(
  http: PluginsHttp,
  id: string,
  request: PairRequest,
): Promise<PluginPairStatus> {
  try {
    return await http.post<PluginPairStatus>(
      '/api/plugins/pair',
      { id, ...request },
      { timeoutMs: PAIR_TIMEOUT_MS },
    );
  } catch (error) {
    if (error instanceof HubError && isRecord(error.data) && error.data.ok === false) {
      return error.data as unknown as PluginPairStatus;
    }
    throw error;
  }
}

/**
 * The plugin's default commands on a Combined device: each over the plugin transport, to this
 * plugin. A sequence stays one, and its steps name this plugin's commands, as another plugin of
 * the device may have one of the same name.
 */
export function pluginCombinedCommands(
  pluginId: string,
  definition: PluginDeviceDefinition | undefined,
): DeviceCommand[] {
  return pluginDefaultCommands(pluginId, definition).map((command) =>
    command.transport === 'macro'
      ? { ...command, macroSteps: pluginSteps(pluginId, command.macroSteps) }
      : { ...command, transport: 'plugin', plugin: pluginId },
  );
}

/** A sequence's steps on a Combined device: its command steps go to this plugin. */
export function pluginSteps(pluginId: string, steps: readonly MacroStep[] = []): MacroStep[] {
  return steps.map((step) =>
    step.command ? { ...step, transport: 'plugin', plugin: pluginId } : step,
  );
}

/**
 * The commands a new device of the plugin starts with: its manifest's `default_commands`, each
 * with its code (`PLUGIN:<id>:<name>` when the manifest gives none) and the range and infrared
 * fallback it declares (docs/PLUGINS.md, docs/API.md 3.2).
 */
export function pluginDefaultCommands(
  pluginId: string,
  definition: PluginDeviceDefinition | undefined,
): DeviceCommand[] {
  return (definition?.default_commands ?? [])
    .filter((command) => typeof command?.name === 'string' && command.name !== '')
    .map((cmd) => {
      if (cmd.transport === 'macro') {
        return {
          name: cmd.name,
          transport: 'macro',
          ...(cmd.commandClass && { commandClass: cmd.commandClass }),
          ...(Array.isArray(cmd.macroSteps) && { macroSteps: cmd.macroSteps }),
        };
      }
      const code = cmd.keyCode || `PLUGIN:${pluginId}:${cmd.name}`;
      return {
        name: cmd.name,
        keyCode: code,
        raw: cmd.raw || code,
        ...(cmd.commandClass && { commandClass: cmd.commandClass }),
        ...(Array.isArray(cmd.range) && { range: cmd.range }),
        ...(cmd.irKeyCode && { irKeyCode: cmd.irKeyCode }),
        ...(cmd.irWhen && { irWhen: cmd.irWhen }),
      };
    });
}

/**
 * The plugin's catalogue of commands (legacy `pluginSelectableCommands`): its default commands,
 * then its optional ones, as a new device's are made; a name given twice (case aside) is kept once.
 */
export function pluginCatalogue(
  pluginId: string,
  definition: PluginDeviceDefinition | undefined,
): DeviceCommand[] {
  const listed = [
    ...(definition?.default_commands ?? []),
    ...(definition?.optional_commands ?? []),
  ];
  const seen = new Set<string>();
  return pluginDefaultCommands(
    pluginId,
    definition && { ...definition, default_commands: listed },
  ).filter(({ name }) => {
    const key = name.toLowerCase();
    if (seen.has(key)) return false;
    seen.add(key);
    return true;
  });
}

/** The plugin's setup declaration, if it provides a schema, remote schema URL, or bundled page. */
export function pluginSetup(plugin: InstalledPlugin): PluginSetup | null {
  const setup = plugin.manifest?.setup;
  if (!setup) return null;
  if (setup.page || setup.schema || setup.schema_url) return setup;
  return null;
}

/** Calls a named setup RPC action on the running plugin (`POST /api/plugins/:id/setup`). */
export async function callPluginSetup(
  http: Pick<HubHttpClient, 'post'>,
  id: string,
  action: string,
  params?: Record<string, unknown>,
  timeoutMs = 10_000,
): Promise<PluginSetupReply> {
  try {
    return await http.post<PluginSetupReply>(
      `/api/plugins/${encodeURIComponent(id)}/setup`,
      { action, ...(params !== undefined ? { params } : {}), timeout_ms: timeoutMs },
      { timeoutMs: Math.min(20_000, Math.max(2_000, timeoutMs + 3_000)) },
    );
  } catch (error) {
    if (error instanceof HubError && isRecord(error.data) && error.data.ok === false) {
      return error.data as unknown as PluginSetupReply;
    }
    throw error;
  }
}

/** Downloads a plugin's bundled HTML setup page through the authenticated Hub client. */
export async function fetchPluginSetupHtml(
  http: Pick<HubHttpClient, 'getBlob'>,
  id: string,
): Promise<string> {
  const blob = await http.getBlob(`/api/plugins/${encodeURIComponent(id)}/setup-page`, {
    headers: { Accept: 'text/html' },
    timeoutMs: 15_000,
  });
  return blob.text();
}

function bytesToHex(bytes: Uint8Array): string {
  return [...bytes].map((b) => b.toString(16).padStart(2, '0')).join('');
}

/**
 * Fetches a declarative setup schema directly in the browser (never stored on the Hub).
 * When `sha256` is given, verifies the response bytes with Web Crypto before parsing.
 */
export async function fetchPluginSetupSchema(
  url: string,
  sha256?: string,
  download: typeof fetch = (input, init) => globalThis.fetch(input, init),
): Promise<PluginSetupSchema> {
  if (!isPluginUrl(url)) {
    throw new Error('Invalid setup schema URL');
  }
  const response = await download(url, { headers: { Accept: 'application/json' } });
  if (!response.ok) {
    throw new Error(`Could not fetch setup schema (HTTP ${response.status})`);
  }
  const buf = await response.arrayBuffer();
  if (sha256) {
    const digest = await globalThis.crypto.subtle.digest('SHA-256', buf);
    const actual = bytesToHex(new Uint8Array(digest)).toLowerCase();
    if (actual !== sha256.toLowerCase()) {
      throw new Error('Setup schema SHA-256 checksum mismatch');
    }
  }
  const text = new TextDecoder().decode(buf);
  const parsed: unknown = JSON.parse(text);
  if (!isRecord(parsed) || !Array.isArray(parsed.sections)) {
    throw new Error('Invalid setup schema format');
  }
  return parsed as unknown as PluginSetupSchema;
}
