import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';
import {
  createThemeStore,
  THEME_STORAGE_KEY,
  type ThemePreference,
} from '../../../lib/design/theme.svelte';
import ThemeField from './ThemeField.svelte';

function store(preference: ThemePreference = 'system') {
  const root = document.createElement('div');
  const saved = new Map<string, string>([[THEME_STORAGE_KEY, preference]]);
  const storage = {
    get: (key: string) => saved.get(key) ?? null,
    set: (key: string, value: string) => void saved.set(key, value),
  };
  return { root, storage, theme: createThemeStore({ root, storage, matchMedia: null }) };
}

describe('ThemeField', () => {
  it('offers System, Dark, Light, Signature and Signature Glass, on the saved choice', () => {
    render(ThemeField, { theme: store('light').theme });

    const group = screen.getByRole('radiogroup', { name: 'Theme' });
    expect([...group.querySelectorAll('input')].map((input) => input.value)).toEqual([
      'system',
      'dark',
      'light',
      'signature',
      'signature-glass',
    ]);
    expect(screen.getByRole('radio', { name: /^System/ })).toHaveAccessibleDescription(
      'Follows the device’s light or dark setting.',
    );
    expect(screen.getByRole('radio', { name: 'Light' })).toBeChecked();
  });

  it('applies a theme at once and saves it', async () => {
    const { root, storage, theme } = store('system');
    render(ThemeField, { theme });

    await userEvent.click(screen.getByRole('radio', { name: 'Light' }));

    expect(root.dataset.theme).toBe('light');
    expect(storage.get(THEME_STORAGE_KEY)).toBe('light');
    expect(screen.getByRole('radio', { name: 'Light' })).toBeChecked();

    await userEvent.click(screen.getByRole('radio', { name: 'Signature' }));
    expect(root.dataset.theme).toBe('signature');
    expect(root.style.colorScheme).toBe('dark');
    expect(storage.get(THEME_STORAGE_KEY)).toBe('signature');
    expect(store('signature').root.dataset.theme).toBe('signature');

    await userEvent.click(screen.getByRole('radio', { name: 'Signature Glass' }));
    expect(root.dataset.theme).toBe('signature-glass');
    expect(root.style.colorScheme).toBe('dark');
    expect(storage.get(THEME_STORAGE_KEY)).toBe('signature-glass');
    expect(store('signature-glass').root.dataset.theme).toBe('signature-glass');

    await userEvent.click(screen.getByRole('radio', { name: /^System/ }));
    // No media query in the test: the system theme is the dark default.
    expect(root.dataset.theme).toBe('dark');
    expect(storage.get(THEME_STORAGE_KEY)).toBe('system');
  });
});
