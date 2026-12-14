import { mount } from 'svelte';
import './lib/design/tokens.css';
import { initTheme } from './lib/design/theme.svelte';
import { initLocale } from './lib/i18n/index.svelte';
import { appHubHttp, appSession, configureAppHub } from './lib/services/app-hub';
import { appTokenName } from './lib/services/auth';
import { configureAuth } from './lib/services/auth.svelte';
import { isTauriShell, loadShellTransport, savedHubOrigin } from './lib/platform/shell';
import App from './App.svelte';

initTheme();

// Inside the Tauri shell the Hub is not the page's origin: the API goes through the shell's
// plugins, to the Hub chosen on the connect screen.
// Constant in each build: the Hub's build drops the shell code and the Tauri plugins entirely.
const shellBuild = import.meta.env.VITE_HNG_SHELL === '1';
const shell = shellBuild && isTauriShell() ? await loadShellTransport() : null;
let hubOrigin = shell ? (savedHubOrigin() ?? (await shell.hubOverride())) : null;
if (shell?.windows && hubOrigin) {
  try {
    hubOrigin = (await shell.windows.select(hubOrigin)).origin;
  } catch {
    shell.windows.notice =
      'Check the selected Hub and local network. You can choose another Hub or forget saved access offline.';
    hubOrigin = null;
  }
}
if (hubOrigin) appHubHttp.setBaseUrl(hubOrigin);

// The kept login goes on the HTTP client before the Hub store opens its first connection. The
// apps keep a personal access token per Hub in the keychain; the Hub's own page keeps its session.
if (shell && hubOrigin) {
  const device = await shell.deviceName().catch(() => '');
  await configureAuth({
    http: appHubHttp,
    store: shell.credentials,
    windows: shell.windows,
    pickPassword: shell.pickPassword,
    hubKey: hubOrigin,
    kind: 'token',
    tokenName: () => appTokenName(device),
  }).restore();
}

// Before the shell mounts: its getHub() must find the store built on the app's HTTP client.
if (!shell || hubOrigin) configureAppHub(shell ?? {});
// Native sessions read the selected Hub's role without loading browser credentials.
if (!shell || hubOrigin) void appSession().start();

try {
  await initLocale();
} catch {
  // The English catalogue is bundled, so the first paint stays in English.
}

const target = document.getElementById('app')!;
let app;
if (shell && !hubOrigin) {
  const { default: ConnectHub } = await import('./lib/platform/ConnectHub.svelte');
  app = mount(ConnectHub, { target, props: { transport: shell } });
} else {
  app = mount(App, { target });
}

export default app;
