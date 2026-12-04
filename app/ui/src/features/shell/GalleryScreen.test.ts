import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';
import GalleryScreen from './GalleryScreen.svelte';

describe('GalleryScreen', () => {
  it('mounts the gallery files it finds', async () => {
    render(GalleryScreen);

    expect(await screen.findByRole('heading', { name: 'navigation' })).toBeTruthy();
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
});
