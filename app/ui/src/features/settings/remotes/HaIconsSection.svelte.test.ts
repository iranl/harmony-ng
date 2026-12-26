import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { fireEvent, render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { HubError } from '../../../lib/services/http';
import { holdNextCall, mockHubHttp } from '../../../test/mock-hub-http';
import type { IconPickerHttp } from '../../../lib/components/IconPicker.svelte';
import type { Device } from '../../../lib/services/types';
import HaIconsSection, { HA_ICON_LEVELS, shownLevels } from './HaIconsSection.svelte';

function renderSection(options: {
  devices?: unknown[];
  icons?: Record<string, string>;
  /** The answer of the Hub's first reads, in turn: 404 is a Hub without the route. */
  failures?: number[];
  pickerBase?: string;
}) {
  let icons = { ...(options.icons ?? {}) };
  const failures = [...(options.failures ?? [])];
  const http = mockHubHttp(
    async (path) => {
      const status = path === '/api/ha-bridge/icons' ? failures.shift() : 404;
      if (status) throw new HubError('http', `HTTP ${status}`, { status });
      return { ok: true, icons };
    },
    async (path, body) => {
      if (path !== '/api/ha-bridge/icons') throw new HubError('http', 'not here', { status: 404 });
      const set = (body as { icons: Record<string, string> }).icons;
      icons = { ...icons, ...set };
      for (const [key, value] of Object.entries(icons)) if (!value) delete icons[key];
      return { ok: true, icons };
    },
  );
  const pickerHttp = {
    baseUrl: options.pickerBase ?? '',
    get: vi.fn(async (path: string) =>
      path === '/api/icons'
        ? ['bulb_on.png', 'plug_on.png']
        : [{ filename: 'custom_kodi.png', url: '/assets/icons/custom_kodi.png', size: 1 }],
    ),
    post: vi.fn(),
    request: vi.fn(async () => ({ ok: true })),
    getBlob: vi.fn(async () => new Blob(['png'], { type: 'image/png' })),
  };
  render(HaIconsSection, {
    props: {
      http,
      devices: (options.devices ?? []) as Device[],
      pickerHttp: pickerHttp as unknown as IconPickerHttp,
    },
  });
  return { http, pickerHttp };
}

const VUDU = '013A19AA-DFB1-40E8-80A3-773C7A0AE986_small.png';

const rowOf = (name: RegExp) => screen.findByRole('button', { name });
const images = () => [...document.querySelectorAll('img')].map((img) => img.getAttribute('src'));
/** The images without the revision of the chosen ones. */
const files = () => images().map((src) => src?.replace(/\?v=\d+$/, ''));
const messages = () => appSnackbar().current?.message;

/** Opens the picker of a row and finds an icon there by its file. */
async function openPicker(row: RegExp, file: string): Promise<HTMLInputElement> {
  await userEvent.click(await rowOf(row));
  const search = await screen.findByRole('searchbox');
  await userEvent.type(search, file.replace('.png', ''));
  return waitFor(() => {
    const tile = screen
      .getAllByRole<HTMLInputElement>('radio')
      .find((input) => input.value === file);
    expect(tile).toBeTruthy();
    return tile!;
  });
}

const useButton = () => screen.getByRole('button', { name: 'Use this icon' });

const lamp = { id: '11', name: 'Lamp', type: 'HomeAssistant', group: 'light' };

afterEach(() => {
  appSnackbar().clear();
  vi.restoreAllMocks();
});

describe('HaIconsSection', () => {
  it('lists the Home Assistant row and the kinds the Hub exports', () => {
    expect(shownLevels(['cover', 'light', 'climate']).map((level) => level.id)).toEqual([
      'homeassistant',
      'ha_light',
      'ha_cover',
      'ha_climate',
    ]);
  });

  it('shows nothing without Home Assistant devices', async () => {
    const { http } = renderSection({ devices: [{ id: '1', name: 'TV', type: 'IR' }] });
    expect(http.get).not.toHaveBeenCalled();
    expect(screen.queryByText('Home Assistant icons')).toBeNull();
  });

  it('has the levels, the groups and the standard images of the Hub and the remote', () => {
    const source = (file: string) => readFileSync(resolve('../../payload/source', file), 'utf8');
    const ids = /rf_ha_icon_id\(int idx\) \{[^}]*?= \{([^}]*)\}/.exec(source('rf_proto.h'))![1]!;
    expect(HA_ICON_LEVELS.map(({ id }) => id)).toEqual(
      [...ids.matchAll(/"([^"]+)"/g)].map(([, id]) => id),
    );
    // resolve_ha_type_icon(): the image of each group without a choice.
    const kinds = source('remote/remote_config.c').split('bool resolve_ha_type_icon')[1]!;
    const stock = [...kinds.split('};')[0]!.matchAll(/\{ "(\w+)",.*\/([^/"]+\.png)" \}/g)];
    expect(HA_ICON_LEVELS.slice(1).map(({ id, group, standard }) => [id, group, standard])).toEqual(
      stock.map(([, group, file]) => [`ha_${group}`, group, file]),
    );
    expect(HA_ICON_LEVELS[0]).toEqual({ id: 'homeassistant', group: '', standard: 'home.png' });
    expect(source('remote/remote_ui_devices.c')).toContain('/asset/notification/home.png";');
  });

  it('names each kind', async () => {
    const devices = HA_ICON_LEVELS.slice(1).map(({ group }) => ({ ...lamp, id: group, group }));
    renderSection({ devices });
    const list = await screen.findByRole('list', { name: 'Home Assistant icons (all remotes)' });
    expect(
      within(list)
        .getAllByRole('button')
        .map((row) => row.textContent?.trim()),
    ).toEqual(
      [
        'Home Assistant row',
        'Lights',
        'Switches',
        'Input booleans',
        'Covers',
        'Fans',
        'Media players',
        'Scenes and scripts',
        'Thermostats',
      ].map((name) => expect.stringMatching(new RegExp(`^${name}\\s*Standard icon$`))),
    );
  });

  it('shows nothing with a Hub that does not know the icons', async () => {
    const { http } = renderSection({ devices: [lamp], failures: [404] });
    await waitFor(() => expect(http.get).toHaveBeenCalledWith('/api/ha-bridge/icons'));
    await new Promise((done) => setTimeout(done));
    expect(screen.queryByText(/Home Assistant icons/)).toBeNull();
    expect(screen.queryByRole('alert')).toBeNull();
  });

  it('says that the icons could not be read, and reads them again on Retry', async () => {
    renderSection({ devices: [lamp], failures: [503] });
    expect(await screen.findByText('The Hub did not send the icons: HTTP 503')).toBeTruthy();
    expect(screen.queryByText('Standard icon')).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(await rowOf(/^Lights/)).toBeTruthy();
    expect(screen.queryByText(/did not send/)).toBeNull();
  });

  it('shows the chosen icon, and goes back to the standard one with the focus on the row', async () => {
    const { http } = renderSection({
      devices: [lamp, { id: '16', name: 'Blinds', type: 'HomeAssistant', group: 'cover' }],
      icons: { ha_light: 'custom_lamp.png' },
    });
    expect(await screen.findByText('Lamp')).toBeTruthy();
    expect(screen.getAllByText('Standard icon')).toHaveLength(2);
    expect(files()).toEqual([
      '/assets/icons/home.png',
      '/assets/icons/custom_lamp.png',
      '/assets/icons/blinds_on.png',
    ]);

    await userEvent.click(screen.getByRole('button', { name: 'Default Lights' }));
    await waitFor(() => expect(screen.getAllByText('Standard icon')).toHaveLength(3));
    expect(http.post).toHaveBeenCalledWith('/api/ha-bridge/icons', { icons: { ha_light: '' } });
    expect(messages()).toBe('Standard icon back. A remote that is asleep gets it when it wakes.');
    await waitFor(async () => expect(document.activeElement).toBe(await rowOf(/^Lights/)));
  });

  it('saves the picked icon with the button of the sheet, not while the keyboard moves', async () => {
    const { http } = renderSection({
      devices: [{ id: '18', name: 'Fan', type: 'HomeAssistant', group: 'fan' }],
    });
    const plug = await openPicker(/Fans/, 'plug_on.png');
    expect((useButton() as HTMLButtonElement).disabled).toBe(true);
    // What an arrow key does to a radio button.
    await fireEvent.click(plug);
    expect(plug.checked).toBe(true);
    expect(http.post).not.toHaveBeenCalled();
    expect(screen.getByRole('dialog', { name: 'Fans' })).toBeTruthy();

    await userEvent.click(useButton());
    expect(screen.queryByRole('dialog')).toBeNull();
    expect(http.post).toHaveBeenCalledExactlyOnceWith('/api/ha-bridge/icons', {
      icons: { ha_fan: 'plug_on.png' },
    });
    await waitFor(() => expect(files()).toContain('/assets/icons/plug_on.png'));
    expect(messages()).toBe('Icon saved. A remote that is asleep gets it when it wakes.');
    expect(document.activeElement).toBe(await rowOf(/^Fans/));
  });

  it('keeps the icon when the sheet is closed, and opens it with the chosen one', async () => {
    const { http } = renderSection({ devices: [lamp], icons: { ha_light: 'bulb_on.png' } });
    await fireEvent.click(await openPicker(/^Lights/, 'plug_on.png'));
    await userEvent.click(screen.getByRole('button', { name: 'Close' }));
    expect(http.post).not.toHaveBeenCalled();
    const bulb = await openPicker(/^Lights/, 'bulb_on.png');
    expect(bulb.checked).toBe(true);
  });

  it('keeps the icon of before when the Hub refuses, and says so', async () => {
    const { http } = renderSection({ devices: [lamp], icons: { ha_light: 'bulb_on.png' } });
    http.post.mockRejectedValue(new HubError('http', 'disk full', { status: 500 }));
    await fireEvent.click(await openPicker(/^Lights/, 'plug_on.png'));
    await userEvent.click(useButton());
    await waitFor(() => expect(messages()).toBe('Could not change the icon: disk full'));
    expect(files()).toContain('/assets/icons/bulb_on.png');
    expect(files()).not.toContain('/assets/icons/plug_on.png');
  });

  it('takes one change at a time, with the rows enabled, and the next one after it', async () => {
    const { http } = renderSection({
      devices: [lamp],
      icons: { ha_light: 'bulb_on.png', homeassistant: 'plug_on.png' },
    });
    const release = holdNextCall(http.post);
    await userEvent.click(await rowOf(/^Default Lights/));
    const row = await rowOf(/^Lights/);
    expect((row as HTMLButtonElement).disabled).toBe(false);
    await userEvent.click(row);
    expect(screen.queryByRole('dialog')).toBeNull();
    await userEvent.click(await rowOf(/^Default Home/));
    expect(http.post).toHaveBeenCalledTimes(1);

    release();
    await waitFor(() => expect(screen.getAllByText('Standard icon')).toHaveLength(1));
    await userEvent.click(await rowOf(/^Lights/));
    expect(await screen.findByRole('dialog', { name: 'Lights' })).toBeTruthy();
  });

  it("reads the images through another Hub's client", async () => {
    const { pickerHttp } = renderSection({
      devices: [lamp],
      icons: { ha_light: 'custom_kodi.png' },
      pickerBase: 'http://hub.test:8089',
    });
    await waitFor(() => expect(pickerHttp.getBlob).toHaveBeenCalledTimes(2));
    await waitFor(() => expect(images().every((src) => src?.startsWith('data:'))).toBe(true));
  });

  it('draws an icon in place of an image that does not load', async () => {
    renderSection({ devices: [lamp], icons: { ha_light: 'custom_gone.png' } });
    const row = await rowOf(/^Lights/);
    expect(row.querySelector('svg')).toBeNull();
    await fireEvent.error(row.querySelector('img')!);
    expect(row.querySelector('img')).toBeNull();
    expect(row.querySelector('svg')).toBeTruthy();
  });

  it('reads the image again after the picker, where it can be replaced', async () => {
    renderSection({ devices: [lamp], icons: { ha_light: 'custom_kodi.png' } });
    const now = vi.spyOn(Date, 'now');
    const row = await rowOf(/^Lights/);
    const before = row.querySelector('img')!.src;
    now.mockReturnValue(42);
    await userEvent.click(row);
    await userEvent.click(screen.getByRole('button', { name: 'Close' }));
    expect(before).not.toContain('?v=42');
    expect(row.querySelector('img')!.src).toContain('/assets/icons/custom_kodi.png?v=42');
    // The remote's own images never change.
    expect(images()).toContain('/assets/icons/home.png');
  });

  it('goes back to the standard icon wherever the deleted one was chosen', async () => {
    const { http, pickerHttp } = renderSection({
      devices: [lamp, { id: '18', name: 'Fan', type: 'HomeAssistant', group: 'fan' }],
      icons: {
        ha_light: 'custom_kodi.png',
        ha_fan: 'custom_kodi.png',
        homeassistant: 'plug_on.png',
      },
    });
    await openPicker(/^Lights/, 'custom_kodi.png');
    await userEvent.click(screen.getByRole('button', { name: 'Delete Kodi' }));
    await userEvent.click(screen.getByRole('button', { name: 'Delete' }));
    await waitFor(() =>
      expect(http.post).toHaveBeenCalledExactlyOnceWith('/api/ha-bridge/icons', {
        icons: { ha_light: '', ha_fan: '' },
      }),
    );
    expect(pickerHttp.request).toHaveBeenCalledTimes(1);
    expect((useButton() as HTMLButtonElement).disabled).toBe(true);
    await userEvent.click(screen.getByRole('button', { name: 'Close' }));
    expect(files()).toEqual([
      '/assets/icons/plug_on.png',
      '/assets/icons/bulb_on.png',
      '/assets/icons/9CCF9A96-B984-4AEB-9227-9B565FF74E06_on.png',
    ]);
  });

  it('names a stock icon as the picker does, never by its id', async () => {
    renderSection({ devices: [lamp], icons: { ha_light: VUDU } });
    expect(await screen.findByText('Vudu')).toBeTruthy();
    expect(screen.queryByText(/013A19AA/i)).toBeNull();
  });
});
