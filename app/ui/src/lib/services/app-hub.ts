import { HubHttpClient } from './http';
import { getHub, type HubStore } from './hub.svelte';

/**
 * The app's one Hub HTTP client. The future sign-in sets its token (`setToken`), the Hubs page
 * its base URL (`setBaseUrl`), and the Hub store reads both from it, so a login reaches the live
 * connection. Empty base URL: the Hub that serves the page.
 */
export const appHubHttp = new HubHttpClient();

/**
 * Configures the Hub store singleton with {@link appHubHttp}. Call once from `main.ts`, before the
 * shell mounts; the shell and the screens then use `getHub()` without options.
 */
export function configureAppHub(): HubStore {
  return getHub({ http: appHubHttp });
}
