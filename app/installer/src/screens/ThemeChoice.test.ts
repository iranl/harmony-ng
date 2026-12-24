import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createThemeStore, THEME_STORAGE_KEY } from '@ui/lib/design/theme.svelte';
import { setLocale } from '@ui/lib/i18n/index.svelte';
import App from '../App.svelte';
import { fakeBackend } from '../test/fake-backend';
import ThemeChoice from './ThemeChoice.svelte';

/** The web app's theme store on an element of its own, with its preference kept in a map. */
function store(saved?: string, systemDark: boolean | null = null) {
  const kept = new Map<string, string>(saved ? [[THEME_STORAGE_KEY, saved]] : []);
  const root = document.createElement('div');
  const media = (query: string) =>
    ({
      matches: systemDark === true,
      media: query,
      addEventListener: () => {},
      removeEventListener: () => {},
    }) as unknown as MediaQueryList;
  const theme = createThemeStore({
    root,
    storage: {
      get: (key) => kept.get(key) ?? null,
      set: (key, value) => void kept.set(key, value),
    },
    matchMedia: systemDark === null ? null : media,
  });
  return { theme, kept, root };
}

describe('ThemeChoice', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  it('offers the system’s theme, light and dark, starting from the saved one', () => {
    render(ThemeChoice, { theme: store('light').theme });
    const select = screen.getByRole('combobox', { name: 'Theme' });
    expect(select).toHaveValue('light');
    expect([...screen.getAllByRole('option')].map((option) => option.textContent)).toEqual([
      'System',
      'Light',
      'Dark',
    ]);
  });

  it('follows the system until the user picks, then applies and keeps the choice', async () => {
    const { theme, kept, root } = store(undefined, false);
    render(ThemeChoice, { theme });
    const select = screen.getByRole('combobox', { name: 'Theme' });
    expect(select).toHaveValue('system');
    expect(root.dataset.theme).toBe('light');
    await userEvent.selectOptions(select, 'dark');
    expect(root.dataset.theme).toBe('dark');
    expect(kept.get(THEME_STORAGE_KEY)).toBe('dark');
    await userEvent.selectOptions(select, 'system');
    expect(root.dataset.theme).toBe('light');
    expect(kept.get(THEME_STORAGE_KEY)).toBe('system');
  });

  it('speaks the window’s language', async () => {
    await setLocale('fr');
    render(ThemeChoice, { theme: store().theme });
    expect(screen.getByRole('combobox', { name: 'Thème' })).toBeInTheDocument();
    expect(screen.getByRole('option', { name: 'Clair' })).toBeInTheDocument();
  });

  it('is in the window’s header, whose logo follows the theme', async () => {
    const { theme } = store('dark');
    render(App, { backend: fakeBackend(), theme });
    const logo = screen.getByRole('img', { name: 'Harmony-NG' });
    expect(logo.getAttribute('src')).toMatch(/logo_dark/);
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Theme' }), 'light');
    expect(logo.getAttribute('src')).toMatch(/logo\.png/);
    // and on the remote screen too
    await userEvent.click(await screen.findByRole('button', { name: 'Install a remote' }));
    expect(await screen.findByRole('heading', { level: 1 })).toHaveTextContent(/remote/i);
    expect(screen.getByRole('combobox', { name: 'Theme' })).toHaveValue('light');
  });
});
