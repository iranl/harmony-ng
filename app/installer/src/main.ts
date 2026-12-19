import { mount } from 'svelte';
import '@ui/lib/design/tokens.css';
import { initTheme } from '@ui/lib/design/theme.svelte';
import { initLocale } from '@ui/lib/i18n/index.svelte';
import App from './App.svelte';

const theme = initTheme();

try {
  await initLocale();
} catch {
  // English is bundled: the window stays in English.
}

mount(App, {
  target: document.getElementById('app')!,
  props: {
    get theme() {
      return theme.resolved;
    },
  },
});
