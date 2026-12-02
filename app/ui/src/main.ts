import { mount } from 'svelte';
import './lib/design/tokens.css';
import { initTheme } from './lib/design/theme.svelte';
import { initLocale } from './lib/i18n/index.svelte';
import App from './App.svelte';

initTheme();

try {
  await initLocale();
} catch {
  // The English catalogue is bundled, so the first paint stays in English.
}

const app = mount(App, {
  target: document.getElementById('app')!,
});

export default app;
