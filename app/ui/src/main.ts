import { mount } from 'svelte';
import './lib/design/tokens.css';
import { initTheme } from './lib/design/theme.svelte';
import App from './App.svelte';

initTheme();

const app = mount(App, {
  target: document.getElementById('app')!,
});

export default app;
