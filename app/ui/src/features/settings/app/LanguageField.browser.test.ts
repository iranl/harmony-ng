import { render, screen, waitFor } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import * as i18n from '../../../lib/i18n/index.svelte';
import LanguageField from './LanguageField.svelte';

// German cannot be loaded in this file: a browser language that fails.
vi.mock('../../../lib/i18n/locales/de', () => {
  throw new Error('offline');
});

describe('LanguageField while the browser language changes', () => {
  it('names the new browser language and offers System again when it cannot be loaded', async () => {
    const languages = vi.spyOn(navigator, 'languages', 'get').mockReturnValue(['en-GB']);
    localStorage.clear();
    await i18n.initLocale();
    render(LanguageField, { snackbar: { show: vi.fn() } });
    const field = screen.getByRole('combobox', { name: 'Language' });
    expect(field).toHaveValue('system');

    languages.mockReturnValue(['de-AT']);
    window.dispatchEvent(new Event('languagechange'));

    expect(await screen.findByRole('option', { name: 'System (Deutsch)' })).toBeInTheDocument();
    await waitFor(() => expect(field).toHaveValue('en'));
    expect(i18n.getLocale()).toBe('en');
  });
});
