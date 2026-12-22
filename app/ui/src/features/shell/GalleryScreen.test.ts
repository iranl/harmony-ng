import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it } from 'vitest';
import GalleryScreen from './GalleryScreen.svelte';

describe('GalleryScreen', () => {
  beforeEach(() => localStorage.clear());

  it('mounts the gallery files it finds', async () => {
    render(GalleryScreen);

    // Each gallery file is a chunk of its own: under a full parallel run, compiling them takes
    // longer than the default second.
    expect(
      await screen.findByRole('heading', { name: 'navigation' }, { timeout: 5000 }),
    ).toBeTruthy();
    expect(screen.getByRole('heading', { name: 'Bottom bar, Remote selected' })).toBeTruthy();
  });

  it('toggles the theme on the document element', async () => {
    render(GalleryScreen);

    const toLight = screen.getByRole('button', { name: 'Use light theme' });
    expect(document.documentElement.dataset['theme']).toBe('dark');

    await userEvent.click(toLight);

    expect(document.documentElement.dataset['theme']).toBe('light');
    expect(screen.getByRole('button', { name: 'Use dark theme' })).toBeTruthy();
  });

  it('switches through the theme store and puts the preference back on exit', async () => {
    const { unmount } = render(GalleryScreen);
    const root = document.documentElement;
    const before = { theme: root.dataset['theme'], scheme: root.style.colorScheme };

    await userEvent.click(screen.getByRole('button', { name: /Use (light|dark) theme/ }));
    expect(root.style.colorScheme).toBe(root.dataset['theme']);

    unmount();

    expect(root.dataset['theme']).toBe(before.theme);
    expect(root.style.colorScheme).toBe(before.scheme);
  });

  it('does not save the theme it shows or the one it puts back on exit', async () => {
    const { unmount } = render(GalleryScreen);

    await userEvent.click(screen.getByRole('button', { name: /Use (light|dark) theme/ }));
    expect(localStorage.length).toBe(0);

    unmount();
    expect(localStorage.length).toBe(0);
  });
});
