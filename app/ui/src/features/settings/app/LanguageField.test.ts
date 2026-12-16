import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import * as i18n from '../../../lib/i18n/index.svelte';
import LanguageField from './LanguageField.svelte';

afterEach(async () => {
  vi.restoreAllMocks();
  await i18n.setLocale('en');
});

describe('LanguageField', () => {
  it('lists the six languages by their own names and switches the app at once', async () => {
    render(LanguageField, { snackbar: { show: vi.fn() } });
    const field = screen.getByRole('combobox', { name: 'Language' });

    expect([...field.querySelectorAll('option')].map((option) => option.textContent)).toEqual([
      'English',
      'Deutsch',
      'Español',
      'Français',
      'Italiano',
      'Nederlands',
    ]);
    await userEvent.selectOptions(field, 'fr');

    expect(await screen.findByRole('combobox', { name: 'Langue' })).toHaveValue('fr');
    expect(i18n.getLocale()).toBe('fr');
  });

  it('keeps the language shown and the focus when the new one cannot be loaded, and says why', async () => {
    vi.spyOn(i18n, 'setLocale').mockRejectedValueOnce(new Error('offline'));
    const snackbar = { show: vi.fn(() => 1) };
    render(LanguageField, { snackbar });
    const field = screen.getByRole('combobox', { name: 'Language' });

    await userEvent.selectOptions(field, 'de');

    expect(snackbar.show).toHaveBeenCalledWith(
      'The language could not be loaded: offline',
      expect.anything(),
    );
    expect(i18n.getLocale()).toBe('en');
    // The same select, back on the language in use: a keyboard user keeps the focus.
    expect(field).toHaveValue('en');
    expect(field).toHaveFocus();
  });
});
