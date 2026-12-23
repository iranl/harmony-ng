import { readFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { afterEach, describe, expect, it } from 'vitest';
import { APP_STORAGE_PREFIX } from '../services/storage';
import { THEME_STORAGE_KEY } from './theme.svelte';

// The app folder, whatever the working folder. A `new URL()` into public/ would be rewritten by
// Vite into the file's served address.
const app = resolve(dirname(fileURLToPath(import.meta.url)), '../../..');
// public/theme-boot.js, run as the page runs it before the app.
const script = readFileSync(resolve(app, 'public/theme-boot.js'), 'utf8');
const boot = () => new Function(script)();
const root = document.documentElement;

afterEach(() => {
  localStorage.clear();
  delete root.dataset.theme;
  root.style.colorScheme = '';
});

describe('theme-boot.js', () => {
  it.each(['dark', 'light', 'signature', 'signature-glass'])(
    'sets a saved %s theme before the app runs',
    (theme) => {
      localStorage.setItem(`${APP_STORAGE_PREFIX}${THEME_STORAGE_KEY}`, theme);

      boot();

      expect(root.dataset.theme).toBe(theme);
      expect(root.style.colorScheme).toBe(theme === 'light' ? 'light' : 'dark');
    },
  );

  it.each([['system'], ['sepia'], [null]])('leaves %s to the media query', (saved) => {
    if (saved) localStorage.setItem(`${APP_STORAGE_PREFIX}${THEME_STORAGE_KEY}`, saved);

    boot();

    expect(root.dataset.theme).toBeUndefined();
  });

  it('is loaded in <head>, before the app', () => {
    const html = readFileSync(resolve(app, 'index.html'), 'utf8');
    const head = html.slice(0, html.indexOf('</head>'));

    expect(head).toContain('<script src="./theme-boot.js"></script>');
  });
});
