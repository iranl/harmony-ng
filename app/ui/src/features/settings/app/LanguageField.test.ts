import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import * as i18n from '../../../lib/i18n/index.svelte';
import LanguageField from './LanguageField.svelte';

afterEach(async () => {
  vi.restoreAllMocks();
  await i18n.setLocale('en');
});

describe('LanguageField', () => {
  it('lists System, then the nine languages by their own names, and switches the app at once', async () => {
    render(LanguageField, { snackbar: { show: vi.fn() } });
    const field = screen.getByRole('combobox', { name: 'Language' });

    expect([...field.querySelectorAll('option')].map((option) => option.textContent)).toEqual([
      'System (English)',
      'English',
      'Deutsch',
      'Español',
      'Français',
      'Italiano',
      'Nederlands',
      'Norsk bokmål',
      'Norsk nynorsk',
      'עברית',
    ]);
    await userEvent.selectOptions(field, 'fr');

    expect(await screen.findByRole('combobox', { name: 'Langue' })).toHaveValue('fr');
    expect(i18n.getLocale()).toBe('fr');
  });

  it('System forgets the choice and shows the browser language, named in the option', async () => {
    vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['de-AT']);
    render(LanguageField, { snackbar: { show: vi.fn() } });
    const field = screen.getByRole('combobox', { name: 'Language' });
    expect(screen.getByRole('option', { name: 'System (Deutsch)' })).toBeInTheDocument();

    await userEvent.selectOptions(field, 'system');

    expect(await screen.findByRole('combobox', { name: 'Sprache' })).toHaveValue('system');
    expect(i18n.getLocale()).toBe('de');
    expect(i18n.isFollowingBrowser()).toBe(true);
  });

  it('shows System while no language is saved', async () => {
    await i18n.followBrowserLocale();
    render(LanguageField, { snackbar: { show: vi.fn() } });

    expect(screen.getByRole('combobox', { name: 'Language' })).toHaveValue('system');
  });

  it('goes back to System when a language picked from it cannot be loaded', async () => {
    await i18n.followBrowserLocale();
    vi.spyOn(i18n, 'setLocale').mockRejectedValueOnce(new Error('offline'));
    render(LanguageField, { snackbar: { show: vi.fn(() => 1) } });
    const field = screen.getByRole('combobox', { name: 'Language' });

    await userEvent.selectOptions(field, 'de');

    await waitFor(() => expect(field).toHaveValue('system'));
  });

  it('shows the language in use, and tries System again, when the browser language is not shown', async () => {
    const languages = vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['en-GB']);
    await i18n.followBrowserLocale();
    // Following the browser, but its language did not load: the app is still in English.
    languages.mockReturnValue(['de-AT']);
    render(LanguageField, { snackbar: { show: vi.fn() } });
    const field = screen.getByRole('combobox', { name: 'Language' });
    expect(field).toHaveValue('en');

    await userEvent.selectOptions(field, 'system');

    expect(await screen.findByRole('combobox', { name: 'Sprache' })).toHaveValue('system');
  });

  it('stays on the language picked when the browser language cannot be loaded', async () => {
    vi.spyOn(i18n, 'followBrowserLocale').mockRejectedValueOnce(new Error('offline'));
    const snackbar = { show: vi.fn(() => 1) };
    render(LanguageField, { snackbar });
    const field = screen.getByRole('combobox', { name: 'Language' });

    await userEvent.selectOptions(field, 'system');

    expect(snackbar.show).toHaveBeenCalledWith(
      'The language could not be loaded: offline',
      expect.anything(),
    );
    expect(field).toHaveValue('en');
    expect(field).toHaveFocus();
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

  it('follows the app when an earlier pick fails while a later one still loads', async () => {
    const realSetLocale = i18n.setLocale;
    let failGerman: (error: Error) => void = () => {};
    let loadFrench: () => void = () => {};
    vi.spyOn(i18n, 'setLocale')
      .mockImplementationOnce(() => new Promise((_, reject) => (failGerman = reject)))
      .mockImplementationOnce(() =>
        new Promise<void>((resolve) => (loadFrench = resolve)).then(() => realSetLocale('fr')),
      );
    render(LanguageField, { snackbar: { show: vi.fn(() => 1) } });
    const field = screen.getByRole('combobox', { name: 'Language' });

    await userEvent.selectOptions(field, 'de');
    await userEvent.selectOptions(field, 'fr');
    failGerman(new Error('offline'));
    await waitFor(() => expect(field).toHaveValue('en'));
    loadFrench();

    await waitFor(() => expect(i18n.getLocale()).toBe('fr'));
    await waitFor(() => expect(field).toHaveValue('fr'));
  });
});
