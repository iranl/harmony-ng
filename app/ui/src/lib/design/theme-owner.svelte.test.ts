import { describe, expect, it } from 'vitest';
import { createThemeStore, type ThemeStore } from './theme.svelte.js';

describe('createThemeStore created inside a component', () => {
  it('keeps applying the theme after that component is gone', () => {
    const root = document.createElement('div');
    let store: ThemeStore | undefined;
    const destroyOwner = $effect.root(() => {
      store = createThemeStore({ root, storage: null, matchMedia: null });
    });
    destroyOwner();

    store?.setPreference('light');

    expect(store?.resolved).toBe('light');
    expect(root.dataset.theme).toBe('light');
  });
});
