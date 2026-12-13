import { HubHttpClient } from './http';
import { getHub, type HubStore } from './hub.svelte';
import { HubsStore } from './hubs.svelte';
import { InventoryStore } from './inventory.svelte';
import { SessionStore } from './session.svelte';
import { appStorage } from './storage';

/**
 * The app's one Hub HTTP client. The session sets its token (`setToken`), the active Hub its base
 * URL (`setBaseUrl`), and the Hub store reads both from it, so a login or a Hub switch reaches the
 * live connection. Empty base URL: the Hub that serves the page.
 */
export const appHubHttp = new HubHttpClient();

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
  session ??= new SessionStore(appHubHttp, appStorage(), appHubs());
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
export function configureAppHub(): HubStore {
  appHubHttp.setBaseUrl(appHubs().baseUrl);
  return getHub({ http: appHubHttp });
}

/**
 * Talks to another Hub: a saved one, or the page's (null). In the order the Hub store needs
 * (services/README.md): the base URL, then that Hub's own session token, then a reconnect when
 * the token stayed the same, which no token change reconnects. Resolves once the session knows
 * the Hub's answer. False for an unknown id: nothing changes. The Hub already in use: nothing
 * changes either, and the connection is not restarted.
 */
export async function selectAppHub(id: string | null): Promise<boolean> {
  // Already the active Hub and the client on it (removeAppHub() unsets the active Hub first).
  if (appHubs().activeId === id && appHubHttp.baseUrl === appHubs().baseUrl) return true;
  if (!appHubs().select(id)) return false;
  const previousToken = appHubHttp.token;
  appHubHttp.setBaseUrl(appHubs().baseUrl);
  const answered = appSession().useHub();
  if (appHubHttp.token === previousToken) getHub().retry();
  await answered;
  return true;
}

/** Forgets a saved Hub and its token; removing the active one moves to the page's Hub. */
export async function removeAppHub(id: string): Promise<void> {
  const wasActive = appHubs().activeId === id;
  appHubs().remove(id);
  if (wasActive) await selectAppHub(null);
}
