import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

const VUDU = '013A19AA-DFB1-40E8-80A3-773C7A0AE986_small.png';

/** A page of its own: nothing read yet. */
async function freshPage() {
  vi.resetModules();
  const catalog = await import('./icon-catalog');
  const { storedIconName } = await import('./icon-name.svelte');
  return { catalog, storedIconName };
}

describe('storedIconName', () => {
  beforeEach(() => vi.resetModules());
  afterEach(() => {
    vi.doUnmock('./icon-catalog');
  });

  it("gives a stock icon's own name once the names are read, and no id before", async () => {
    const { storedIconName } = await freshPage();
    expect(storedIconName(VUDU)).toBe('');
    expect(storedIconName('bulb_on.png')).toBe('Bulb on');
    await vi.waitFor(() => expect(storedIconName(VUDU)).toBe('Vudu'));
    expect(storedIconName('bulb_on.png')).toBe('Light Bulb (On)');
    expect(storedIconName('bulb_on')).toBe('Light Bulb (On)');
  });

  it('names an uploaded icon, and one without a stock name, by its file', async () => {
    const { storedIconName } = await freshPage();
    expect(storedIconName('custom_living-lamp.png')).toBe('Living lamp');
    storedIconName(VUDU);
    await vi.waitFor(() => expect(storedIconName(VUDU)).toBe('Vudu'));
    expect(storedIconName('home.png')).toBe('Home');
    expect(storedIconName('constructor')).toBe('Constructor');
  });

  it('names the icons by their files when the names cannot be read', async () => {
    vi.doMock('./icon-catalog', async (original) => ({
      ...(await original<typeof import('./icon-catalog')>()),
      loadStockIcons: () => Promise.reject(new Error('offline')),
    }));
    const { storedIconName } = await import('./icon-name.svelte');
    expect(storedIconName(VUDU)).toBe('');
    await vi.waitFor(() => expect(storedIconName(VUDU)).toMatch(/^013A19AA/));
  });
});
