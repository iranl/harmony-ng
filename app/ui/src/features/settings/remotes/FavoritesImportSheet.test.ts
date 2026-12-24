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

function setup(
  current = 0,
  customIcons: { filename: string }[] = [],
  { devices = [lamp, cable], deviceId = '8' }: { devices?: Device[]; deviceId?: string } = {},
) {
  const http = {
    post: vi.fn(async (path: string, body: { name?: string }) =>
      path === '/api/custom-icons'
        ? { ok: true, filename: `custom_${body.name}.png` }
        : { ok: true, commandId: 'new' },
    ),
    // the Hub's stock icons, then its uploaded ones
    get: vi.fn(async (path: string) =>
      path === '/api/icons' ? ['own_icon.png'] : { ok: true, icons: customIcons },
    ),
  };
  const loadCatalog = vi.fn(async () => catalog);
  const iconPng = vi.fn(async (item: OnlineIconItem) => `data:image/png;base64,${item.id}`);
  const onimport = vi.fn();
  const onclose = vi.fn();
  const { unmount } = render(FavoritesImportSheet, {
    props: {
      devices,
      deviceId,
      current,
      http: http as unknown as HubHttpClient,
      loadCatalog,
      iconPng,
      onimport,
      onclose,
    },
  });
  return { http, onimport, onclose, loadCatalog, iconPng, unmount };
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
        // by the sequence's id: the one there already, the one the save gave
        { label: 'One', deviceId: '7', command: 'Channel 1', commandId: 'c1', transport: 'macro' },
        {
          label: 'Twenty-two',
          deviceId: '7',
          command: 'Channel 22',
          commandId: 'new',
          transport: 'macro',
        },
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
        commandId: 'c1',
        commandClass: 'fire_once',
        macroSteps: [expect.objectContaining({ command: 'Number1' })],
      }),
    );
    expect(onimport).toHaveBeenCalledWith(expect.any(Array), true, 0);
  });

  it('never saves over a command of the name that is no sequence', async () => {
    const user = userEvent.setup();
    const learned = { name: 'Channel 5', keyCode: 'F9470P2328S1194', id: 'l5' };
    const { http } = setup(0, [], {
      devices: [{ ...cable, commands: [...cable.commands, learned] }],
    });
    await user.type(screen.getByLabelText('Channel list'), '5,Five{enter}6,Six');
    expect(
      screen.getByText('Line 1: the device has a command of this name that is no sequence'),
    ).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Import 1 channel' }));
    expect(http.post).toHaveBeenCalledTimes(1);
    expect(http.post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ name: 'Channel 6' }),
    );
  });

  it('says in the preview when it replaces a sequence of the name with other steps', async () => {
    const user = userEvent.setup();
    const own = {
      name: 'Channel 7',
      id: 'c7',
      transport: 'macro',
      macroSteps: [{ type: 'command' as const, command: 'Guide' }],
    };
    setup(0, [], { devices: [{ ...cable, commands: [...cable.commands, own] }] });
    await user.type(screen.getByLabelText('Channel list'), '7,Seven{enter}1,One');
    expect(screen.getAllByText('replaces the sequence of this name')).toHaveLength(1);
  });

  it('opens on the device it is given, among those with digits', () => {
    const second: Device = { ...cable, id: '9', name: 'Satellite' };
    setup(0, [], { devices: [lamp, cable, second], deviceId: '9' });
    expect(screen.getByLabelText('Device that tunes')).toHaveTextContent('Satellite');
  });

  it('reads a picked file, also one that is not UTF-8', async () => {
    const user = userEvent.setup();
    setup();
    const bytes = new Uint8Array([0x31, 0x2c, 0x54, 0xe9, 0x6c, 0xe9]); // "1,Télé" in Windows-1252
    await user.upload(
      screen.getByLabelText('Or read a file (CSV, text, M3U)'),
      new File([bytes], 'list.csv', { type: 'text/csv' }),
    );
    expect(await screen.findByText('Télé')).toBeInTheDocument();
    expect(screen.getByLabelText('Channel list')).toHaveValue('1,Télé');
  });

  it('stops when closed while it saves, and hands nothing over', async () => {
    const user = userEvent.setup();
    const { http, onimport, onclose } = setup();
    let release: () => void = () => {};
    http.post.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          release = () => resolve({ ok: true, commandId: 'first' });
        }),
    );
    await user.type(screen.getByLabelText('Channel list'), '5,Five{enter}6,Six{enter}7,Seven');
    await user.click(screen.getByRole('button', { name: 'Import 3 channels' }));
    expect(http.post).toHaveBeenCalledTimes(1);
    await user.click(screen.getByRole('button', { name: 'Close' }));
    expect(onclose).toHaveBeenCalled();
    release();
    await new Promise((resolve) => setTimeout(resolve, 20));
    expect(http.post).toHaveBeenCalledTimes(1);
    expect(onimport).not.toHaveBeenCalled();
  });

  it('stops when the page is left while it saves (Back)', async () => {
    const user = userEvent.setup();
    const { http, onimport, unmount } = setup();
    let release: () => void = () => {};
    http.post.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          release = () => resolve({ ok: true, commandId: 'first' });
        }),
    );
    await user.type(screen.getByLabelText('Channel list'), '5,Five{enter}6,Six');
    await user.click(screen.getByRole('button', { name: 'Import 2 channels' }));
    unmount();
    release();
    await new Promise((resolve) => setTimeout(resolve, 20));
    expect(http.post).toHaveBeenCalledTimes(1);
    expect(onimport).not.toHaveBeenCalled();
  });

  it('keeps the focus on the icon switch while the catalog loads', async () => {
    const user = userEvent.setup();
    const { loadCatalog } = setup();
    let done: (items: OnlineIconItem[]) => void = () => {};
    loadCatalog.mockImplementationOnce(() => new Promise((resolve) => (done = resolve)));
    const toggle = screen.getByRole('switch', { name: 'Match icons from the online catalog' });
    await user.click(toggle);
    expect(toggle).not.toBeDisabled();
    expect(toggle).toHaveFocus();
    await user.click(toggle); // off again while it loads: the one download goes on
    await user.click(toggle);
    done(catalog);
    await screen.findByLabelText('Prefer logos of');
    expect(toggle).toBeChecked();
    expect(toggle).toHaveFocus();
    expect(loadCatalog).toHaveBeenCalledTimes(1);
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
      'own_icon.png',
      undefined,
    ]);
    expect(missed).toBe(0);
  });

  it('gives two logos whose names have no Latin letters a file each', async () => {
    const user = userEvent.setup();
    const { http, onimport, loadCatalog } = setup();
    loadCatalog.mockResolvedValue(
      ['Перший', 'Другий'].map((name) => ({ ...catalog[0]!, id: `ua/${name}`, name })),
    );
    await user.type(screen.getByLabelText('Channel list'), '1,Перший{enter}2,Другий');
    await user.click(screen.getByRole('switch', { name: 'Match icons from the online catalog' }));
    await screen.findByText('Icons found for 2 of 2 channels.');
    await user.click(screen.getByRole('button', { name: 'Import 2 channels' }));

    expect(http.post.mock.calls.filter(([path]) => path === '/api/custom-icons')).toHaveLength(2);
    const icons = onimport.mock.calls[0]![0].map((f: { icon?: string }) => f.icon);
    // also apart without the channel number, which a later import may use again
    expect(new Set(icons.map((icon: string) => icon.replace(/^custom_\d+_/, ''))).size).toBe(2);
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
