import { describe, expect, it, vi } from 'vitest';
import { getAppThemes, refreshAppThemes } from './app-themes';

describe('app themes service', () => {
  it("reads the Hub's app themes", async () => {
    const get = vi.fn(async () => ({
      ok: true,
      themes: [{ id: 'ocean', name: 'Ocean', base: 'dark', tokens: { '--canvas': '#000' } }],
    }));

    expect(await getAppThemes({ get } as never)).toEqual([
      { id: 'ocean', name: 'Ocean', base: 'dark', tokens: { '--canvas': '#000' } },
    ]);
    expect(get).toHaveBeenCalledWith('/api/plugins/app-themes');
  });

  it('gives the store the list, and leaves it alone when the Hub cannot answer', async () => {
    const theme = { setAppThemes: vi.fn() };
    await refreshAppThemes({ get: async () => ({ themes: [] }) } as never, theme);
    expect(theme.setAppThemes).toHaveBeenCalledWith([]);

    theme.setAppThemes.mockClear();
    await refreshAppThemes(
      {
        get: async () => {
          throw new Error('404');
        },
      } as never,
      theme,
    );
    expect(theme.setAppThemes).not.toHaveBeenCalled();
  });

  it('drops a list that arrives after a switch to another Hub', async () => {
    const theme = { setAppThemes: vi.fn() };
    const http = { baseUrl: 'http://a', get: async () => ({ themes: [] }) };
    const pending = refreshAppThemes(http as never, theme);
    http.baseUrl = 'http://b';
    await pending;
    expect(theme.setAppThemes).not.toHaveBeenCalled();
  });
});
