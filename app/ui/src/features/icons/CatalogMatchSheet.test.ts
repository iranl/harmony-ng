import { fireEvent, render, screen, waitFor } from '@testing-library/svelte';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import type { OnlineIconItem } from '../../lib/icons/onlineCatalog';
import CatalogMatchSheet from './CatalogMatchSheet.svelte';

const catalog: OnlineIconItem[] = [
  { source: 'simple-icons', id: 'xbox', name: 'Xbox', url: 'https://cdn.test/xbox.svg' },
  { source: 'simple-icons', id: 'sonos', name: 'Sonos', url: 'https://cdn.test/sonos.svg' },
];

const mocks = vi.hoisted(() => ({
  load: vi.fn(),
  picture: vi.fn(),
  upload: vi.fn(),
}));

vi.mock('../../lib/icons/onlineCatalog', async (actual) => ({
  ...(await actual<typeof import('../../lib/icons/onlineCatalog')>()),
  loadOnlineCatalog: mocks.load,
}));
vi.mock('../../lib/icons/catalog-apply', () => ({
  catalogPicture: mocks.picture,
  uploadItemPicture: mocks.upload,
}));
vi.mock('../../lib/services/customIcons', async (actual) => ({
  ...(await actual<typeof import('../../lib/services/customIcons')>()),
  getCustomIconLimits: async () => ({ max_icon_bytes: 16384, max_count: 50, max_total_bytes: 1 }),
}));

const items = [
  { id: '1', name: 'Console', icon: 'xbox.png' },
  { id: '2', name: 'Speaker', icon: 'sonos.png' },
  { id: '3', name: 'Own', icon: 'device_3.png' },
  { id: '4', name: 'Lamp', icon: 'light.png' },
];

beforeEach(() => {
  mocks.load.mockReset().mockResolvedValue({ manifest: {}, items: catalog, fromCache: true });
  mocks.picture.mockReset().mockImplementation(async (entry: OnlineIconItem) => {
    return `data:image/png;base64,${btoa(entry.id)}`;
  });
  mocks.upload.mockReset().mockImplementation(async (_http, kind, id) => `${kind}_${id}.png`);
});

describe('CatalogMatchSheet', () => {
  it('offers the catalog picture of each item without its own, and sets those ticked', async () => {
    const save = vi.fn(async () => {});
    const onclose = vi.fn();
    render(CatalogMatchSheet, { open: true, kind: 'device', items, save, onclose });

    const console = await screen.findByRole('checkbox', { name: /Console/ });
    const speaker = await screen.findByRole('checkbox', { name: /Speaker/ });
    expect(screen.queryByRole('checkbox', { name: /Own|Lamp/ })).toBeNull();
    await waitFor(() => expect(speaker).toBeEnabled());
    await fireEvent.click(speaker);

    await fireEvent.click(screen.getByRole('button', { name: 'Use 1 picture' }));

    await waitFor(() => expect(onclose).toHaveBeenCalled());
    expect(console).toBeChecked();
    expect(mocks.upload).toHaveBeenCalledTimes(1);
    expect(mocks.upload).toHaveBeenCalledWith(
      expect.anything(),
      'device',
      '1',
      `data:image/png;base64,${btoa('xbox')}`,
    );
    expect(save).toHaveBeenCalledWith('1', 'device_1.png');
  });

  it('keeps an item whose picture could not be set, for another try', async () => {
    const save = vi.fn(async (id: string) => {
      if (id === '2') throw new Error('Hub busy');
    });
    const onclose = vi.fn();
    render(CatalogMatchSheet, { open: true, kind: 'activity', items, save, onclose });

    const apply = await screen.findByRole('button', { name: 'Use 2 pictures' });
    await waitFor(() => expect(apply).toBeEnabled());
    await fireEvent.click(apply);

    expect(await screen.findByText(/Speaker: Hub busy/)).toBeInTheDocument();
    expect(screen.queryByRole('checkbox', { name: /Console/ })).toBeNull();
    expect(screen.getByRole('checkbox', { name: /Speaker/ })).toBeInTheDocument();
    expect(onclose).not.toHaveBeenCalled();
  });

  it('says so when the catalog has nothing to offer', async () => {
    mocks.load.mockResolvedValue({ manifest: {}, items: [], fromCache: true });
    const props = { open: true, kind: 'device' as const, items, save: vi.fn(), onclose: vi.fn() };
    render(CatalogMatchSheet, props);

    expect(
      await screen.findByText('The catalog has no picture for the items without their own.'),
    ).toBeInTheDocument();
  });
});
