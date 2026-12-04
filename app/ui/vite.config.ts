import { svelte } from '@sveltejs/vite-plugin-svelte';
import { defineConfig } from 'vitest/config';

// The Hub serves the build from an arbitrary path, so every asset URL is relative.
export default defineConfig({
  base: './',
  plugins: [svelte()],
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
