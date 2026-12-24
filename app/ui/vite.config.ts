import { createHash } from 'node:crypto';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { svelte } from '@sveltejs/vite-plugin-svelte';
import { defineConfig } from 'vitest/config';
import { packCatalogs } from './scripts/pack-catalogs.ts';

// The release the app is built from (the repository's VERSION), shown with the Hub's versions.
const appVersion = readFileSync(new URL('../../VERSION', import.meta.url), 'utf8').trim();

// The remote screen renderer (tools/remote_render) is the one the Hub serves for its web UI, in
// the web root's assets/, which build/build_webui.py fills before it builds this app. The Hub
// serves assets/ as immutable: the app imports the renderer with a hash of those files, so each
// new renderer is fetched again. A build without them (CI, npm run dev) hashes nothing.
const servedAssets = new URL('../../payload/www/assets/', import.meta.url);
const rendererHash = createHash('sha256');
if (existsSync(servedAssets)) {
  const files = readdirSync(servedAssets, { recursive: true, encoding: 'utf8' })
    .filter((file) => /^(remote_(preview|render)\.|themes[\\/])/.test(file))
    .sort();
  for (const file of files) {
    rendererHash.update(file).update(readFileSync(new URL(file, servedAssets)));
  }
}

// The Hub serves the build from an arbitrary path, so every asset URL is relative.
export default defineConfig({
  base: './',
  plugins: [svelte(), packCatalogs()],
  define: {
    __APP_VERSION__: JSON.stringify(appVersion),
    __REMOTE_RENDERER_VERSION__: JSON.stringify(rendererHash.digest('hex').slice(0, 12)),
  },
  // Vite 8's baseline-widely-available default, pinned so a Vite major cannot move it.
  // It keeps the build usable on the "phone from 2018" of docs/UI_DESIGN.md section 16.
  build: {
    target: ['chrome111', 'edge111', 'firefox114', 'safari16.4', 'ios16.4'],
    // The licences of the packages in the bundle (Svelte, the Phosphor icons...), served next to
    // the app: their MIT licences ask for the notice to come with the copies.
    license: { fileName: 'licenses.txt' },
    // One stylesheet for the whole app instead of one per lazy chunk (70 files on 16/12, most
    // under 1 KiB): gzip does better on one file than on many small ones, and the Hub's update
    // package holds each file in whole 4 KB pages of /tmp. The page loads it with index.html.
    cssCodeSplit: false,
    // What 8 or more of the lazy chunks import goes in one chunk instead of many, most of them
    // under 1 KiB: 23 KiB and 41 files less on 22/12, with a smaller first load. A lower count
    // makes the first load carry code that few screens use.
    rolldownOptions: {
      output: { codeSplitting: { groups: [{ name: 'shared', minShareCount: 8, minSize: 0 }] } },
    },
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
    testTimeout: 20_000, // more than the 5 s a findBy waits (setup.ts)
  },
});
