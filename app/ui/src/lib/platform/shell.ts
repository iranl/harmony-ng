import {
  parseStoredLogin,
  StorageCredentialStore,
  type CredentialStore,
  type StoredLogin,
} from '../services/auth';
import type { HubFetch } from '../services/http';
import { isHubDestination } from '../services/hubAddress';
import { LocalStorageStore } from '../services/storage';
import { WindowsAccounts, retirePlaintextLogins, noFallback } from './windows-accounts';

export {
  forgetHubOrigin,
  isTauriShell,
  saveHubOrigin,
  savedHubOrigin,
  SHELL_HUB_KEY,
} from './shell-hub';
import type { HubWebSocket } from '../services/wsTypes';

/**
 * The Tauri shell (`app/shell`), when the UI runs inside the app instead of a page the Hub serves.
 *
 * The Hub refuses requests from web origins other than its own and `localhost` (docs/API.md,
 * "Requests from web pages"); the app's origin is `tauri://localhost`. So inside the shell the
 * Hub API goes through the Rust side: `tauri-plugin-http` with the `Origin` header removed, and
 * `tauri-plugin-websocket`, which sends none. The plugins are loaded only inside the shell, so the
 * build the Hub serves never runs them.
 */

/** `10.0.0.5`, `hub.local:8089` or `http://10.0.0.5:8089/` become `http://host:8089`. */
export function normalizeHubOrigin(input: string): string | null {
  const trimmed = input.trim();
  if (!trimmed) return null;
  const withScheme = /^[a-z]+:\/\//i.test(trimmed) ? trimmed : `http://${trimmed}`;
  try {
    const url = new URL(withScheme);
    if (url.protocol !== 'http:' && url.protocol !== 'https:') return null;
    if (
      !url.hostname ||
      url.username ||
      url.password ||
      url.pathname !== '/' ||
      url.search ||
      url.hash ||
      !isHubDestination(url.href)
    )
      return null;
    const port =
      url.port || (url.protocol === 'http:' ? (/:80\/?$/.test(withScheme) ? '80' : '8089') : '');
    return `${url.protocol}//${url.hostname}${port ? `:${port}` : ''}`;
  } catch {
    return null;
  }
}

export interface DiscoveredHub {
  id: string;
  name: string;
  origin: string;
  version: string | null;
  auth: boolean;
}

export interface ShellTransport {
  fetch: HubFetch;
  socketFactory: (url: string) => HubWebSocket;
  /** Hubs answering mDNS; rejects with `unsupported` where the shell has no discovery yet. */
  discover(timeoutMs?: number): Promise<DiscoveredHub[]>;
  platform(): Promise<string>;
  pickPassword?: () => Promise<[string, string] | null>;
  /** Debug builds of the shell: the Hub from the `HNG_HUB` environment variable, if set. */
  hubOverride(): Promise<string | null>;
  /** Sign-in tokens in the system keychain (macOS, iOS); the UI's storage elsewhere. */
  credentials: CredentialStore;
  windows?: WindowsAccounts;
  /** This device's name, for the access token's name on the Hub. */
  deviceName(): Promise<string>;
}

type Invoke = <T>(command: string, args?: Record<string, unknown>) => Promise<T>;

/**
 * Keychain through the shell's `credential_*` commands. Where the shell has no store
 * (`unsupported`: Linux and Android) the login goes to the UI's storage instead.
 * Windows has an independent native session and must never take this fallback.
 */
export class KeychainCredentialStore implements CredentialStore {
  private readonly fallback: CredentialStore;
  private supported = true;

  constructor(
    private readonly invoke: Invoke,
    fallback?: CredentialStore,
  ) {
    this.fallback = fallback ?? new StorageCredentialStore(new LocalStorageStore());
  }

  private async attempt<T>(run: () => Promise<T>, fallback: () => Promise<T>): Promise<T> {
    if (!this.supported) return fallback();
    try {
      return await run();
    } catch (error) {
      if (String(error).includes('unsupported')) {
        this.supported = false;
        return fallback();
      }
      throw error;
    }
  }

  load(hubKey: string): Promise<StoredLogin | null> {
    return this.attempt(
      async () =>
        parseStoredLogin(await this.invoke<string | null>('credential_get', { account: hubKey })),
      () => this.fallback.load(hubKey),
    );
  }

  save(hubKey: string, login: StoredLogin): Promise<void> {
    return this.attempt(
      () => this.invoke<void>('credential_set', { account: hubKey, value: JSON.stringify(login) }),
      () => this.fallback.save(hubKey, login),
    );
  }

  remove(hubKey: string): Promise<void> {
    return this.attempt(
      () => this.invoke<void>('credential_delete', { account: hubKey }),
      () => this.fallback.remove(hubKey),
    );
  }
}

export async function loadShellTransport(): Promise<ShellTransport> {
  const [{ fetch: pluginFetch }, { default: PluginWebSocket }, { invoke }] = await Promise.all([
    import('@tauri-apps/plugin-http'),
    import('@tauri-apps/plugin-websocket'),
    import('@tauri-apps/api/core'),
  ]);

  // A platform lookup failure must not select a plaintext fallback on Windows.
  const platform = await invoke<string>('shell_platform');
  const windows = platform === 'windows' ? new WindowsAccounts(invoke) : undefined;
  if (windows) {
    retirePlaintextLogins();
    window.addEventListener('pagehide', () => {
      void windows.cancel();
    });
  }
  const fetch: HubFetch = (input, init) => {
    const headers = new Headers(init.headers);
    // An empty Origin makes the plugin drop the header (feature `unsafe-headers`), as a script
    // or the Home Assistant integration would.
    headers.set('Origin', '');
    return pluginFetch(input, { ...init, headers, maxRedirections: 0 });
  };

  return {
    windows,
    fetch: windows?.fetch ?? fetch,
    socketFactory: (url) => new ShellSocket(url, PluginWebSocket, windows),
    discover: (timeoutMs) => invoke<DiscoveredHub[]>('discover_hubs', { timeoutMs }),
    platform: async () => platform,
    pickPassword:
      ['macos', 'ios'].includes(platform) && window.location.protocol === 'tauri:'
        ? () => invoke<[string, string] | null>('pick_hub_password')
        : undefined,
    hubOverride: () => invoke<string | null>('shell_hub_override'),
    credentials: windows ? noFallback : new KeychainCredentialStore(invoke),
    deviceName: () => invoke<string>('shell_device_name'),
  };
}

type PluginSocketClass = typeof import('@tauri-apps/plugin-websocket').default;
type PluginSocket = InstanceType<PluginSocketClass>;

const CONNECTING = 0;
const OPEN = 1;
const CLOSING = 2;
const CLOSED = 3;

/** A {@link HubWebSocket} over `tauri-plugin-websocket`, so `HubWsClient` drives it unchanged. */
export class ShellSocket implements HubWebSocket {
  readyState = CONNECTING;
  onopen: ((event: Event) => void) | null = null;
  onmessage: ((event: MessageEvent) => void) | null = null;
  onclose: ((event: CloseEvent) => void) | null = null;
  onerror: ((event: Event) => void) | null = null;

  private socket: PluginSocket | null = null;
  private closeRequested = false;

  constructor(url: string, Plugin: PluginSocketClass, windows?: WindowsAccounts) {
    (windows ? windows.socket(url, Plugin) : Plugin.connect(url)).then(
      (socket) => {
        if (this.closeRequested) {
          void socket.disconnect().catch(() => undefined);
          this.finish(1000, '', true);
          return;
        }
        this.socket = socket;
        socket.addListener((message) => {
          if (message.type === 'Text') {
            this.onmessage?.(new MessageEvent('message', { data: message.data }));
          } else if (message.type === 'Close') {
            this.finish(message.data?.code ?? 1005, message.data?.reason ?? '', true);
          }
        });
        this.readyState = OPEN;
        this.onopen?.(new Event('open'));
      },
      () => {
        this.onerror?.(new Event('error'));
        this.finish(1006, '', false);
      },
    );
  }

  send(data: string): void {
    if (this.readyState !== OPEN || !this.socket) throw new Error('WebSocket is not open');
    this.socket.send(data).catch(() => {
      this.onerror?.(new Event('error'));
      this.finish(1006, '', false);
    });
  }

  close(code = 1000, reason = ''): void {
    if (this.readyState === CLOSED || this.readyState === CLOSING) return;
    this.closeRequested = true;
    if (!this.socket) return; // finished once connect settles
    this.readyState = CLOSING;
    void this.socket.disconnect().catch(() => undefined);
    this.finish(code, reason, true);
  }

  private finish(code: number, reason: string, wasClean: boolean): void {
    if (this.readyState === CLOSED) return;
    this.readyState = CLOSED;
    this.socket = null;
    this.onclose?.(new CloseEvent('close', { code, reason, wasClean }));
  }
}
