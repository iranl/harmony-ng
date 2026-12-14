import { endLogin } from './app-token';
import { getAuth } from './auth.svelte';
import { HubHttpClient, type HubFetch } from './http';
import { getHub, type HubStore } from './hub.svelte';
import { HubsStore } from './hubs.svelte';
import { InventoryStore } from './inventory.svelte';
import { SessionStore } from './session.svelte';
import { appStorage } from './storage';
import type { HubWebSocket } from './wsTypes';

let hostFetch: HubFetch = (input, init) => globalThis.fetch(input, init);

/**
 * The app's one Hub HTTP client. The session sets its token (`setToken`), the active Hub its base
 * URL (`setBaseUrl`), and the Hub store reads both from it, so a login or a Hub switch reaches the
 * live connection. Empty base URL: the Hub that serves the page.
 */
export const appHubHttp = new HubHttpClient({ fetch: (input, init) => hostFetch(input, init) });

/** What a host app (the Tauri shell) supplies instead of the browser's `fetch` and `WebSocket`. */
export interface AppHubHost {
  fetch?: HubFetch;
  socketFactory?: (url: string) => HubWebSocket;
}

let hubs: HubsStore | null = null;
let session: SessionStore | null = null;
let inventory: InventoryStore | null = null;

/** The Hubs the app knows and the active one, created on first use. */
export function appHubs(): HubsStore {
  hubs ??= new HubsStore(appStorage());
  return hubs;
}

/** The app's session on {@link appHubHttp}, for the active Hub, created on first use. */
export function appSession(): SessionStore {
  session ??= new SessionStore(appHubHttp, appStorage(), appHubs(), getAuth());
  return session;
}

/**
 * The active Hub's devices, created on first use, after {@link configureAppHub}. It follows the
 * Hub store of that time, which lives as long as the app.
 */
export function appInventory(): InventoryStore {
  inventory ??= new InventoryStore(appHubHttp, getHub());
  return inventory;
}

/**
 * Points {@link appHubHttp} at the active Hub and configures the Hub store singleton with it. Call
 * once from `main.ts`, before the shell mounts; the shell and the screens then use `getHub()`
 * without options.
 */
export function configureAppHub(host: AppHubHost = {}): HubStore {
  if (host.fetch) hostFetch = host.fetch;
  if (!getAuth()) appHubHttp.setBaseUrl(appHubs().baseUrl);
  return getHub({ http: appHubHttp, socketFactory: host.socketFactory });
}

/**
 * Talks to another Hub: a saved one, or the page's (null), in the order of {@link reloadAppHub}.
 * False for an unknown id: nothing changes. The Hub already in use: nothing changes either, and
 * the connection is not restarted.
 */
export async function selectAppHub(id: string | null): Promise<boolean> {
  if (getAuth()) return false;
  // Already the active Hub and the client on it (removeAppHub() unsets the active Hub first).
  if (appHubs().activeId === id && appHubHttp.baseUrl === appHubs().baseUrl) return true;
  if (!appHubs().select(id)) return false;
  await reloadAppHub();
  return true;
}

/**
 * Follows the active Hub after a switch, or after its address or kept login changed: the base
 * URL, then that Hub's own token, then a reconnect when the token stayed the same, which no token
 * change reconnects. Resolves once the session knows the Hub's answer.
 */
export async function reloadAppHub(): Promise<void> {
  if (getAuth()) return;
  appHubHttp.setBaseUrl(appHubs().baseUrl);
  // Changing origins clears the bearer without firing a token event. Compare after that reset.
  const previousToken = appHubHttp.token;
  const answered = appSession().useHub();
  if (appHubHttp.token === previousToken) getHub().retry();
  await answered;
}

/**
 * A client for a Hub other than the active one (the scan, the Hub form's Test, an app token made
 * or deleted), so the app's client keeps its Hub, token and 401 hook.
 */
export function hubClient(baseUrl: string): HubHttpClient {
  if (getAuth()) throw new Error('Use the native Hub picker');
  return new HubHttpClient({ baseUrl, fetch: hostFetch });
}

/**
 * Forgets a saved Hub and its token; removing the active one moves to the page's Hub. The app
 * token is deleted on the Hub first (docs/UI_INVENTORY.md 17.04). False when the Hub could not
 * delete it: the Hub is forgotten anyway, and an admin can revoke the token there.
 */
export async function removeAppHub(id: string): Promise<boolean> {
  if (getAuth()) return false;
  const hub = appHubs().hubs.find((saved) => saved.id === id);
  const login = appHubs().login(id);
  const ended = hub && login ? await endLogin(hubClient(hub.url), login) : true;
  const wasActive = appHubs().activeId === id;
  appHubs().remove(id);
  if (wasActive) await selectAppHub(null);
  return ended;
}
