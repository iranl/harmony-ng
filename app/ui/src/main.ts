import { mount } from 'svelte';
import './lib/design/tokens.css';
import { initTheme } from './lib/design/theme.svelte';
import { initLocale } from './lib/i18n/index.svelte';
import { appSession, configureAppHub } from './lib/services/app-hub';
import { takeSsoReturn } from './lib/services/session.svelte';
import App from './App.svelte';

initTheme();
// Before the shell mounts: its getHub() must find the store built on the app's HTTP client, and
// the socket it opens must carry the stored session token.
configureAppHub();
// A single sign-on that came back: its fragment leaves the address before the router reads it,
// and its session is kept before start() reads the account.
const ssoReturn = takeSsoReturn();
if (ssoReturn) await appSession().finishSso(ssoReturn);
void appSession().start();

const target = document.getElementById('app')!;

/**
 * No language could be loaded, so this text is not in the language files. Reloading also helps a
 * page from before an update, which asks for files the Hub no longer has.
 */
function showLoadError(error: unknown): void {
  console.error(error);
  const message = document.createElement('p');
  message.role = 'alert';
  message.style.padding = 'var(--space-5)';
  message.textContent = 'The app could not be loaded. Reload the page.';
  target.replaceChildren(message);
}

// Asked for once more on a failure: a single request may be lost on weak Wi-Fi. Firefox and older
// Chrome keep a failed import until the page is reloaded (whatwg/html#6768): they show the
// message at once.
await initLocale()
  .catch(initLocale)
  .then(() => mount(App, { target }), showLoadError);
