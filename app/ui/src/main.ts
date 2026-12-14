import { mount } from 'svelte';
import './lib/design/tokens.css';
import { initTheme } from './lib/design/theme.svelte';
import { initLocale } from './lib/i18n/index.svelte';
import { appSession, configureAppHub } from './lib/services/app-hub';
import App from './App.svelte';

initTheme();
// Before the shell mounts: its getHub() must find the store built on the app's HTTP client, and
// the socket it opens must carry the stored session token.
configureAppHub();
void appSession().start();

try {
  await initLocale();
} catch {
  // The English catalogue is bundled, so the first paint stays in English.
}

const app = mount(App, {
  target: document.getElementById('app')!,
});

export default app;
