import '@testing-library/jest-dom/vitest';
import { setLocale } from '../lib/i18n/index.svelte';

// Svelte's size bindings (bind:offsetWidth) observe with ResizeObserver, which jsdom lacks. jsdom
// lays nothing out either, so an observer that never reports keeps the sizes at 0.
globalThis.ResizeObserver ??= class {
  observe(): void {}
  unobserve(): void {}
  disconnect(): void {}
};

// Nor does it scroll: only a browser test can tell where a page ends up.
if (typeof Element !== 'undefined') Element.prototype.scrollIntoView ??= () => undefined;

// The app loads a language before it mounts (src/main.ts): the components under test read English.
if (typeof window !== 'undefined') {
  await setLocale('en');
  localStorage.clear();
}
