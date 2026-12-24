import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { OnlineIconItem } from '../../../lib/icons/onlineCatalog';
import type { HubHttpClient } from '../../../lib/services/http';
import type { Device } from '../../../lib/services/types';
import FavoritesImportSheet from './FavoritesImportSheet.svelte';
import { channelSteps } from './favorites-import';

const digits = Array.from({ length: 10 }, (_, d) => ({ name: `Number${d}`, id: `n${d}` }));
const cable: Device = {
  id: '7',
  name: 'Cable Box',
  type: 'IR',
  commands: [
    ...digits,
    { name: 'Enter', id: 'ent' },
    // an earlier import of channel 1, with Enter
    {
      name: 'Channel 1',
      id: 'c1',
      transport: 'macro',
      macroSteps: channelSteps('1', digits, { name: 'Enter', id: 'ent' }),
    },
  ],
};
const lamp: Device = { id: '8', name: 'Lamp', type: 'IR', commands: [{ name: 'PowerOn' }] };

const catalog: OnlineIconItem[] = [
  { source: 'tv-logos', id: 'uk/one', name: 'One', url: 'https://x/one.png', country: 'uk' },
  { source: 'tv-logos', id: 'uk/two', name: 'Two', url: 'https://x/two.png', country: 'uk' },
];

function setup(current = 0, customIcons: { filename: string }[] = []) {
  const http = {
    post: vi.fn(async (path: string, body: { name?: string }) =>
      path === '/api/custom-icons'
        ? { ok: true, filename: `custom_${body.name}.png` }
        : { ok: true, commandId: 'new' },
    ),
    get: vi.fn(async () => ({ ok: true, icons: customIcons })),
  };
  const loadCatalog = vi.fn(async () => catalog);
  const iconPng = vi.fn(async (item: OnlineIconItem) => `data:image/png;base64,${item.id}`);
  const onimport = vi.fn();
  const onclose = vi.fn();
  render(FavoritesImportSheet, {
    props: {
      devices: [lamp, cable],
      deviceId: '8',
      current,
      http: http as unknown as HubHttpClient,
      loadCatalog,
      iconPng,
      onimport,
      onclose,
    },
  });
  return { http, onimport, loadCatalog, iconPng };
}

beforeEach(() => setLocale('en'));

describe('FavoritesImportSheet', () => {
  it('saves a sequence for each new channel and imports the favourites', async () => {
    const user = userEvent.setup();
    const { http, onimport } = setup(2);
    await user.type(screen.getByLabelText('Channel list'), '1,One{enter}22,Twenty-two{enter}x,No');
    expect(screen.getByText('2 channels to import, 1 skipped.')).toBeInTheDocument();
    expect(screen.getByText('Line 3: no channel number')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Import 2 channels' }));

    // channel 1 exists with the same keys: only 22 is saved, on the device with digits
    expect(http.post).toHaveBeenCalledTimes(1);
    expect(http.post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({
        deviceId: '7',
        name: 'Channel 22',
        transport: 'macro',
        macroSteps: [
          expect.objectContaining({ command: 'Number2' }),
          { type: 'delay', delay: 300 },
          expect.objectContaining({ command: 'Number2' }),
          { type: 'delay', delay: 300 },
          expect.objectContaining({ command: 'Enter' }),
        ],
      }),
    );
    expect(onimport).toHaveBeenCalledWith(
      [
        { label: 'One', deviceId: '7', command: 'Channel 1' },
        { label: 'Twenty-two', deviceId: '7', command: 'Channel 22' },
      ],
      false,
      0,
    );
  });

  it('leaves Enter out when turned off and replaces when asked', async () => {
    const user = userEvent.setup();
    const { http, onimport } = setup(1);
    await user.type(screen.getByLabelText('Channel list'), '1,One');
    await user.click(screen.getByRole('switch', { name: 'Send Enter after the number' }));
    await user.click(screen.getByRole('radio', { name: 'Replace the present favourites' }));
    await user.click(screen.getByRole('button', { name: 'Import 1 channel' }));
    // the stored Channel 1 sends Enter: it is saved again without it
    expect(http.post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({
        name: 'Channel 1',
        oldName: 'Channel 1',
        macroSteps: [expect.objectContaining({ command: 'Number1' })],
      }),
    );
    expect(onimport).toHaveBeenCalledWith(expect.any(Array), true, 0);
  });

  it('says so when no device has the digit commands', () => {
    const http = { post: vi.fn() };
    render(FavoritesImportSheet, {
      props: {
        devices: [lamp],
        deviceId: '8',
        current: 0,
        http: http as unknown as HubHttpClient,
        onimport: vi.fn(),
        onclose: vi.fn(),
      },
    });
    expect(screen.getByText(/No device has the digit commands/)).toBeInTheDocument();
  });

  it('reports a failed save with how far it got', async () => {
    const user = userEvent.setup();
    const { http, onimport } = setup();
    http.post.mockRejectedValueOnce(new Error('offline'));
    await user.type(screen.getByLabelText('Channel list'), '5,Five');
    await user.click(screen.getByRole('button', { name: 'Import 1 channel' }));
    expect(
      await screen.findByText('The import stopped after 0 sequences: offline'),
    ).toBeInTheDocument();
    expect(onimport).not.toHaveBeenCalled();
  });

  it('downloads the catalog only when asked, and adds the matched icons as custom icons', async () => {
    const user = userEvent.setup();
    const { http, onimport, loadCatalog, iconPng } = setup(0, [{ filename: 'custom_two.png' }]);
    await user.type(
      screen.getByLabelText('Channel list'),
      '1,One{enter}2,Two{enter}3,Three,own_icon{enter}4,Four',
    );
    expect(loadCatalog).not.toHaveBeenCalled();
    await user.click(screen.getByRole('switch', { name: 'Match icons from the online catalog' }));
    expect(loadCatalog).toHaveBeenCalledTimes(1);
    expect(await screen.findByText('Icons found for 2 of 4 channels.')).toBeInTheDocument();
    expect(screen.getByText('icon: One')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Import 4 channels' }));

    // "Two" is on the Hub already: only "One" is drawn and uploaded
    expect(iconPng).toHaveBeenCalledTimes(1);
    expect(http.post).toHaveBeenCalledWith('/api/custom-icons', {
      name: 'one',
      image_base64: 'data:image/png;base64,uk/one',
    });
    const [favorites, , missed] = onimport.mock.calls[0]!;
    expect(favorites.map((f: { icon?: string }) => f.icon)).toEqual([
      'custom_one.png',
      'custom_two.png',
      'own_icon',
      undefined,
    ]);
    expect(missed).toBe(0);
  });

  it('counts the icons a refused upload leaves out, and tries no more after it', async () => {
    const user = userEvent.setup();
    const { http, onimport, iconPng } = setup();
    http.post.mockImplementation(async (path: string) => {
      if (path === '/api/custom-icons') throw new Error('full');
      return { ok: true, commandId: 'new' };
    });
    await user.type(screen.getByLabelText('Channel list'), '1,One{enter}2,Two');
    await user.click(screen.getByRole('switch', { name: 'Match icons from the online catalog' }));
    await screen.findByText('Icons found for 2 of 2 channels.');
    await user.click(screen.getByRole('button', { name: 'Import 2 channels' }));
    expect(iconPng).toHaveBeenCalledTimes(1);
    const [favorites, , missed] = onimport.mock.calls[0]!;
    expect(favorites.every((f: { icon?: string }) => f.icon === undefined)).toBe(true);
    expect(missed).toBe(2);
  });

  it('says so when the catalog cannot be loaded and turns the match off', async () => {
    const user = userEvent.setup();
    const { loadCatalog } = setup();
    loadCatalog.mockRejectedValueOnce(new Error('offline'));
    await user.click(screen.getByRole('switch', { name: 'Match icons from the online catalog' }));
    expect(
      await screen.findByText('The icon catalog could not be loaded: offline'),
    ).toBeInTheDocument();
    expect(
      screen.getByRole('switch', { name: 'Match icons from the online catalog' }),
    ).not.toBeChecked();
  });
});
