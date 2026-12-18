import { fileURLToPath } from 'node:url';
import { svelte } from '@sveltejs/vite-plugin-svelte';
import { defineConfig } from 'vitest/config';

// The web app's sources: its design tokens, components, icons and translations, used as they are.
const ui = fileURLToPath(new URL('../ui/src', import.meta.url));

export default defineConfig({
  base: './',
  plugins: [svelte()],
  // The web app's theme-boot.js sets a saved theme before the first paint, as in the web app.
  publicDir: fileURLToPath(new URL('../ui/public', import.meta.url)),
  resolve: {
    alias: { '@ui': ui },
    // The web app's files import Svelte too: one runtime for both, this app's.
    dedupe: ['svelte'],
    // Resolve Svelte's client runtime in tests instead of its server entry.
    conditions: ['module', 'browser', 'development|production'],
  },
  server: {
    port: 5174,
    strictPort: true,
    // Tauri serves the app from this dev server; the web app's sources live beside it. The test
    // of the window's texts reads install_hub.py's message keys from its source.
    fs: { allow: ['..', fileURLToPath(new URL('../../tools/install_hub.py', import.meta.url))] },
  },
  // The WebViews Tauri 2 runs on: WebView2 (Chromium) on Windows, WebKit on macOS and Linux.
  build: { target: ['chrome111', 'safari16.4'] },
  test: {
    environment: 'jsdom',
    globals: true,
    include: ['src/**/*.test.ts'],
    setupFiles: ['./src/test/setup.ts'],
  },
});
