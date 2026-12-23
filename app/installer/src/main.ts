import { mount } from 'svelte';
import '@ui/lib/design/tokens.css';
import { initTheme } from '@ui/lib/design/theme.svelte';
import { initLocale } from '@ui/lib/i18n/index.svelte';
import App from './App.svelte';

const theme = initTheme();

await initLocale();

mount(App, { target: document.getElementById('app')!, props: { theme } });
