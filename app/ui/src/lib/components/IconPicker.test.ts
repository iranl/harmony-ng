import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterAll, describe, expect, it, vi } from 'vitest';
import { HubError, type HubHttpClient } from '../services/http';
import {
  customIconsFixture,
  iconNamesFixture,
  uploadedIconFixture,
} from '../../test/fixtures/icons';
import IconPicker from './IconPicker.svelte';

// The page load, before IconPicker.svelte is read: the uploaded icons' revision starts there.
const PAGE_LOAD = vi.hoisted(() => {
  const time = new Date('2026-12-16T08:00:00Z');
  vi.setSystemTime(time);
  return time.getTime();
});
afterAll(() => vi.useRealTimers());

// jsdom neither decodes nor draws images: the drawing is custom-icon.test.ts's.
vi.mock('../icons/custom-icon', async (actual) => ({
  ...(await actual<typeof import('../icons/custom-icon')>()),
  decodeImage: vi.fn(async () => ({}) as HTMLImageElement),
  resizeIcon: vi.fn(() => ({
    dataUrl: 'data:image/png;base64,x',
    base64: 'x',
    size: 64,
    bytes: 9,
  })),
  suggestsInvert: vi.fn(() => false),
}));

const own = [
  { key: 'tv', label: 'TV / display', paths: ['M0 0h1'] },
  { key: 'fan', label: 'Fan', paths: ['M1 1h1'] },
];

const drawn = ['M9 9h1'];

/** A Hub that answers the icon routes as the fixtures say, and records the deletes. */
function hub(options: { lists?: (path: string) => Promise<unknown> } = {}) {
  let custom = customIconsFixture;
  // The answer is what the Hub held when asked, even when it comes late.
  const get = vi.fn(async (path: string) => {
    const answer = path === '/api/icons' ? iconNamesFixture : custom.slice();
    await options.lists?.(path);
    return answer;
  });
  const request = vi.fn(async (path: string) => {
    const filename = decodeURIComponent(path.split('filename=')[1]);
    custom = custom.filter((icon) => icon.filename !== filename);
    return { ok: true, deleted: filename };
  });
  const post = vi.fn(async () => uploadedIconFixture);
  const http = { baseUrl: '', get, request, post, getBlob: vi.fn() };
  return { http: http as unknown as HubHttpClient & typeof http, get, request, post };
}

function open(value = 'tv', http = hub().http) {
  const onchange = vi.fn();
  const snackbar = { show: vi.fn(() => 1) };
  render(IconPicker, {
    label: 'Icon',
    choices: own,
    choicesCategory: 'devices',
    value,
    onchange,
    draw: () => drawn,
    http,
    snackbar,
  });
  return { onchange, snackbar };
}

const icons = () => screen.getByRole('radiogroup', { name: 'Icon' });
const tiles = () => within(icons()).getAllByRole('radio');
const category = (name: string) => userEvent.click(screen.getByRole('button', { name }));
const search = (text: string) =>
  userEvent.type(screen.getByRole('searchbox', { name: 'Search icons' }), text);
const image = (name: string) =>
  screen
    .getByRole('radio', { name: new RegExp(`^${name} `) })
    .closest('label')
    ?.querySelector('img')
    ?.getAttribute('src');
/** Opens the custom icon form and picks an image file. */
async function chooseFile(name: string): Promise<void> {
  await userEvent.click(screen.getByText('Add your own icon'));
  await userEvent.upload(
    document.querySelector<HTMLInputElement>('input[type="file"]')!,
    new File(['png'], name, { type: 'image/png' }),
  );
  await screen.findByRole('button', { name: 'Upload' });
}

/** The stock set and the Hub's lists have been read. */
const loaded = () => screen.findByRole('radio', { name: /^Kodi / });

describe('IconPicker', () => {
  it('shows the app’s own icons at once, then every icon of the Hub and the stock set', async () => {
    open('fan');

    expect(screen.getByRole('radio', { name: 'Fan' })).toBeChecked();
    // The stored icon first, then the others in their order.
    expect(
      tiles()
        .slice(0, 2)
        .map((tile) => tile.getAttribute('value')),
    ).toEqual(['fan', 'tv']);

    await loaded();
    // By default only built-in, uploaded, and Hub-served stock icons are shown (no 600+ generic tiles).
    expect(tiles().map((tile) => tile.getAttribute('value'))).toEqual([
      'fan',
      'tv',
      'activity_12.png',
      'custom_kodi.png',
      'receiver.png',
      'bulb_on.png',
    ]);
    expect(tiles()[2]).toHaveAccessibleName('Activity 12 activity_12.png');
    expect(tiles()[3]).toHaveAccessibleName('Kodi custom_kodi.png');
    // Toggling remote-only icons reveals the full stock catalog.
    await userEvent.click(
      screen.getByRole('button', { name: 'Show remote-only icons without Hub previews' }),
    );
    expect(screen.getByText(/^6\d\d icons$/)).toBeInTheDocument();
    // GUID filenames are never rendered in tile captions.
    expect(screen.queryByText(/3AEBFA09-DE9A-46F5-86FB-AC5E585295FB/i)).toBeNull();
  });

  it('selects an icon stored with `.png` on the same icon without it, offered once', async () => {
    open('TV.png');
    await loaded();

    expect(screen.getByRole('radio', { name: 'TV / display' })).toBeChecked();
    // The Hub's tv.png is the app's own TV icon.
    await search('tv.png');
    expect(screen.queryAllByRole('radio').map((tile) => tile.getAttribute('value'))).not.toContain(
      'tv.png',
    );
  });

  it('shows a stored icon from far down the list first', async () => {
    open('212.png');
    await loaded();

    expect(tiles()[0]).toHaveAccessibleName(/^Window Blinds/);
    expect(tiles()[0]).toBeChecked();
    await category('Commands');
    expect(tiles()[0]).toHaveAccessibleName(/^Window Blinds/);
  });

  it('keeps a stored icon found nowhere as the current icon, drawn as the app draws it', async () => {
    open('gone_icon.png');
    await loaded();

    const current = screen.getByRole('radio', { name: 'Current icon' });
    expect(current).toBeChecked();
    expect(tiles()[0]).toBe(current);
  });

  it('draws a stock icon the Hub serves with its image, the others as the app draws them', async () => {
    open();
    await loaded();
    await userEvent.click(
      screen.getByRole('button', { name: 'Show remote-only icons without Hub previews' }),
    );
    await search('bulb');

    const served = screen
      .getByRole('radio', { name: 'Light Bulb (On) bulb_on.png' })
      .closest('label')!;
    expect(served.querySelector('img')).toHaveAttribute('src', '/assets/icons/bulb_on.png');
    const drawnTile = screen
      .getByRole('radio', { name: 'Light Bulb (Off) bulb_off.png' })
      .closest('label')!;
    expect(drawnTile.querySelector('img')).toBeNull();
    expect(drawnTile.querySelector('path')).toHaveAttribute('d', drawn[0]);
  });

  it('filters by category and search, and says when nothing matches', async () => {
    const { onchange } = open();
    await loaded();

    await category('Custom');
    expect(tiles().map((tile) => tile.getAttribute('value'))).toEqual([
      'activity_12.png',
      'custom_kodi.png',
    ]);
    // The category stays chosen when pressed again.
    await category('Custom');
    expect(screen.getByRole('button', { name: 'Custom' })).toHaveAttribute('aria-pressed', 'true');

    await category('Devices');
    expect(screen.getByRole('radio', { name: 'Fan' })).toBeInTheDocument();
    await search('zzz');
    expect(screen.getByText('No icon matches.')).toBeInTheDocument();
    expect(screen.getByText('0 icons')).toBeInTheDocument();

    await userEvent.clear(screen.getByRole('searchbox', { name: 'Search icons' }));
    await category('Home');
    await search('bulb_on');
    await userEvent.click(screen.getByRole('radio', { name: 'Light Bulb (On)' }));
    expect(onchange).toHaveBeenCalledWith('bulb_on.png');
  });

  it('shows the icons in batches of 48, and starts again with one on a new search', async () => {
    open();
    await loaded();
    await userEvent.click(
      screen.getByRole('button', { name: 'Show remote-only icons without Hub previews' }),
    );

    expect(tiles()).toHaveLength(48);
    await userEvent.click(screen.getByRole('button', { name: 'Show more icons' }));
    expect(tiles()).toHaveLength(96);

    await search('a');
    expect(tiles()).toHaveLength(48);
    await category('Custom');
    expect(screen.queryByRole('button', { name: 'Show more icons' })).toBeNull();
  });

  it('still offers the stock icons when the Hub cannot be read, and reads again on Retry', async () => {
    let refuse = true;
    const { http, get } = hub({
      lists: async () => {
        if (refuse) throw new HubError('network', 'Cannot reach the Hub');
      },
    });
    open('tv', http);

    expect(await screen.findByText(/The Hub’s icons could not be read/)).toBeInTheDocument();
    expect(screen.getByText(/^6\d\d icons$/)).toBeInTheDocument();
    expect(screen.queryByRole('radio', { name: /^Kodi / })).toBeNull();

    refuse = false;
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    await loaded();
    expect(screen.queryByText(/could not be read/)).toBeNull();
    expect(get).toHaveBeenCalledTimes(4);
  });

  it('keeps the uploaded icons when only the names of the Hub’s icons cannot be read', async () => {
    const { http, post } = hub({
      lists: async (path) => {
        if (path === '/api/icons') throw new HubError('http', 'Busy', { status: 503 });
      },
    });
    open('tv', http);

    expect(await screen.findByText(/could not be read: Busy/)).toBeInTheDocument();
    await loaded();
    await chooseFile('kodi.png');
    expect(screen.getByText('An icon has this name: uploading replaces it.')).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Upload' }));
    expect(
      screen.getByRole('dialog', { name: 'Replace the icon custom_kodi.png?' }),
    ).toBeInTheDocument();
    expect(post).not.toHaveBeenCalled();
  });

  it('asks before any upload while the uploaded icons cannot be read', async () => {
    const { http, post } = hub({
      lists: async (path) => {
        if (path !== '/api/icons') throw new HubError('http', 'Busy', { status: 503 });
      },
    });
    open('tv', http);
    const unchecked = /icon list could not be read: an icon with this name would be replaced/;

    expect(await screen.findByText(/The Hub’s icons could not be read: Busy/)).toBeInTheDocument();
    await chooseFile('new lamp.png');
    expect(screen.getByText(unchecked)).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Upload' }));
    const dialog = screen.getByRole('dialog', {
      name: 'Replace the icon custom_new_lamp.png?',
    });
    expect(within(dialog).getByText(unchecked)).toBeInTheDocument();
    expect(post).not.toHaveBeenCalled();

    await userEvent.click(within(dialog).getByRole('button', { name: 'Replace' }));
    await waitFor(() => expect(post).toHaveBeenCalledTimes(1));
  });

  it('keeps the icons read before when a later read fails', async () => {
    let refuse = false;
    const { http } = hub({
      lists: async () => {
        if (refuse) throw new HubError('http', 'Busy', { status: 503 });
      },
    });
    open('tv', http);
    await loaded();

    refuse = true;
    await category('Custom');
    await userEvent.click(screen.getByRole('button', { name: 'Delete Kodi' }));
    await userEvent.click(screen.getByRole('button', { name: 'Delete' }));

    expect(await screen.findByText(/could not be read: Busy/)).toBeInTheDocument();
    expect(screen.getByRole('radio', { name: /^Kodi / })).toBeInTheDocument();
  });

  it('shows only the last of two reads when the first answers late', async () => {
    let hold = false;
    const waiting: (() => void)[] = [];
    const { http } = hub({
      lists: () =>
        hold ? new Promise<void>((resolve) => waiting.push(resolve)) : Promise.resolve(),
    });
    open('tv', http);
    await loaded();
    await category('Custom');

    // The read after the first delete waits; the one after the second answers at once.
    hold = true;
    await userEvent.click(screen.getByRole('button', { name: 'Delete Kodi' }));
    await userEvent.click(screen.getByRole('button', { name: 'Delete' }));
    await waitFor(() => expect(waiting).toHaveLength(2));
    hold = false;
    await userEvent.click(screen.getByRole('button', { name: 'Delete Activity 12' }));
    await userEvent.click(screen.getByRole('button', { name: 'Delete' }));
    await screen.findByText('No icon matches.');

    // The late answer still lists Activity 12: it is not shown.
    waiting.forEach((resolve) => resolve());
    await new Promise((resolve) => setTimeout(resolve));
    expect(screen.queryByRole('radio', { name: /^Activity 12 / })).toBeNull();
  });

  it('deletes an uploaded icon after asking, then lists the icons again', async () => {
    const { http, request } = hub();
    const { snackbar } = open('tv', http);
    await loaded();

    // Only the uploaded tiles have a delete button: the Hub would answer one for a stock file too.
    expect(
      screen.getAllByRole('button', { name: /^Delete / }).map((each) => each.ariaLabel),
    ).toEqual(['Delete Activity 12', 'Delete Kodi']);
    const before = image('Activity 12');
    await userEvent.click(screen.getByRole('button', { name: 'Delete Kodi' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Delete the icon Kodi?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Delete' }));

    expect(request).toHaveBeenCalledWith('/api/custom-icons?filename=custom_kodi.png', {
      method: 'DELETE',
    });
    await waitFor(() => expect(screen.queryByRole('radio', { name: /^Kodi / })).toBeNull());
    expect(snackbar.show).toHaveBeenCalledWith('Kodi deleted');
    // The uploaded icons get new addresses, so a replaced one is not drawn from the old copy.
    expect(image('Activity 12')).not.toBe(before);
  });

  it('gives the uploaded icons addresses from the page load, new ones after an upload', async () => {
    const { http } = hub();
    const { onchange } = open('tv', http);
    await loaded();
    const first = image('Kodi');
    // The page load, moved on by the uploads and deletes of the tests before this one.
    const revision = Number(/^\/assets\/icons\/custom_kodi\.png\?v=(\d+)$/.exec(first ?? '')?.[1]);
    expect(revision - PAGE_LOAD).toBeGreaterThanOrEqual(0);
    expect(revision - PAGE_LOAD).toBeLessThan(100);

    await chooseFile('living lamp.png');
    await userEvent.click(screen.getByRole('button', { name: 'Upload' }));

    await waitFor(() => expect(onchange).toHaveBeenCalledWith('custom_living_lamp.png'));
    await waitFor(() => expect(image('Kodi')).not.toBe(first));
  });

  it('keeps an uploaded icon when the delete is cancelled or refused', async () => {
    const { http, request } = hub();
    request.mockRejectedValueOnce(new HubError('http', 'Read-only', { status: 500 }));
    const { snackbar } = open('tv', http);
    await loaded();

    await userEvent.click(screen.getByRole('button', { name: 'Delete Kodi' }));
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(request).not.toHaveBeenCalled();

    await userEvent.click(screen.getByRole('button', { name: 'Delete Kodi' }));
    await userEvent.click(screen.getByRole('button', { name: 'Delete' }));
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith(
        'Kodi could not be deleted: Read-only',
        expect.anything(),
      ),
    );
    expect(screen.getByRole('radio', { name: /^Kodi / })).toBeInTheDocument();
  });
});
