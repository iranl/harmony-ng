import { readFileSync } from 'node:fs';
import { svelte } from '@sveltejs/vite-plugin-svelte';
import { defineConfig } from 'vitest/config';

// The release the app is built from (the repository's VERSION), shown with the Hub's versions.
const appVersion = readFileSync(new URL('../../VERSION', import.meta.url), 'utf8').trim();

// The Hub serves the build from an arbitrary path, so every asset URL is relative.
export default defineConfig({
  base: './',
  plugins: [svelte()],
  define: { __APP_VERSION__: JSON.stringify(appVersion) },
  // Vite 8's baseline-widely-available default, pinned so a Vite major cannot move it.
  // It keeps the build usable on the "phone from 2018" of docs/UI_DESIGN.md section 16.
  build: {
    target: ['chrome111', 'edge111', 'firefox114', 'safari16.4', 'ios16.4'],
    // The licences of the packages in the bundle (Svelte, the Phosphor icons...), served next to
    // the app: their MIT licences ask for the notice to come with the copies.
    license: { fileName: 'licenses.txt' },
  },
  // Resolve Svelte's client runtime in tests instead of its server entry.
  resolve: {
    conditions: ['module', 'browser', 'development|production'],
  },
  test: {
    environment: 'jsdom',
    globals: true,
    include: ['src/**/*.{test,spec}.{js,ts}'],
    setupFiles: ['./src/test/setup.ts'],
  },
});
