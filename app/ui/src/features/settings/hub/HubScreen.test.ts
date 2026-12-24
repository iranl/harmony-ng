import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { setLocale } from '../../../lib/i18n/index.svelte';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import { HubError } from '../../../lib/services/http';
import { LocalStorageStore } from '../../../lib/services/storage';
import type { HubSettings } from '../../../lib/services/types';
import { hubSettingsFixture } from '../../../test/fixtures/settings';
import { HubUpdate } from '../../update/hub-update.svelte';
import HubScreen from './HubScreen.svelte';
import { configHub } from '../../../test/harness/config-hub.svelte';
import { holdNextCall, mockHubHttp } from '../../../test/mock-hub-http';

/** A Hub that stores what it is sent, trimmed as `POST /api/settings` answers it. */
function fakeHub(stored: HubSettings = { ...hubSettingsFixture }) {
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      if (path === '/api/settings') return { ...stored };
      throw new HubError('http', 'not here', { status: 404 });
    },
    async (path: string, body: Partial<HubSettings>): Promise<unknown> => {
      if (path === '/api/settings') Object.assign(stored, body);
      return { ...stored };
    },
  );
  return { http, stored };
}

function renderScreen(http: ReturnType<typeof fakeHub>['http'], hub = configHub()) {
  const props = {
    http,
    hub,
    update: new HubUpdate(http, new LocalStorageStore(null), { show: vi.fn() }),
  };
  const router = createRouter();
  render(HubScreen, { props, context: routerContext(router) });
  return router;
}

const save = () => screen.getByRole('button', { name: 'Save' });

afterEach(() => {
  appSnackbar().clear();
  vi.restoreAllMocks();
});

describe('HubScreen', () => {
  it('keeps what was typed and chosen when the language changes (UI_INVENTORY 19.06)', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    const name = await screen.findByRole('textbox', { name: 'Hub name' });
    await userEvent.clear(name);
    await userEvent.type(name, 'Den');
    await userEvent.click(screen.getByRole('radio', { name: 'Amber' }));

    try {
      await setLocale('fr');
      // Only the texts change: the same field, with its value, and the same choice.
      expect(await screen.findByRole('textbox', { name: 'Nom du Hub' })).toBe(name);
      expect(name).toHaveValue('Den');
      expect(screen.getByRole('radio', { name: 'Orange' })).toBeChecked();
      expect(screen.getByRole('button', { name: 'Enregistrer' })).toBeEnabled();
      expect(http.post).not.toHaveBeenCalled();
    } finally {
      await setLocale('en');
    }
  });

  it('waits for the save before leaving, without asking', async () => {
    const { http } = fakeHub();
    const router = renderScreen(http);
    await userEvent.type(await screen.findByRole('textbox', { name: 'Hub name' }), ' 2');
    const answer = holdNextCall(http.post);
    await userEvent.click(save());
    await router.navigate('/remote');
    expect(router.leavePending).toBe(false);
    expect(router.path).toBe('/');

    answer();
    await waitFor(() => expect(router.path).toBe('/remote'));
  });

  it('saves only what changed, then shows what the Hub stored', async () => {
    const { http, stored } = fakeHub();
    renderScreen(http);
    const name = await screen.findByRole('textbox', { name: 'Hub name' });
    expect(name).toHaveValue('Test Hub');
    expect(save()).toBeDisabled();

    await userEvent.clear(name);
    await userEvent.type(name, '  Living room  ');
    await userEvent.click(screen.getByRole('radio', { name: 'Amber' }));
    await userEvent.click(screen.getByRole('switch', { name: /Blink on command/ }));
    expect(save()).toBeEnabled();
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith('/api/settings', {
      hub_name: 'Living room',
      led_mode: 'amber',
      led_ack: true,
    });
    expect(stored.hub_name).toBe('Living room');
    await waitFor(() => expect(name).toHaveValue('Living room'));
    expect(save()).toBeDisabled();
    expect(appSnackbar().current?.message).toBe('Hub settings saved');
  });

  it('turns the light off at night, and refuses the same time twice', async () => {
    const { http } = fakeHub({ ...hubSettingsFixture, led_night_enabled: false });
    renderScreen(http);
    const night = await screen.findByRole('switch', { name: /Off at night/ });
    expect(screen.queryByRole('combobox', { name: 'Off from' })).toBeNull();
    await userEvent.click(night);
    const start = screen.getByRole('combobox', { name: 'Off from' });
    const end = screen.getByRole('combobox', { name: 'On again at' });
    expect(start).toHaveValue('22:00');
    expect(end).toHaveValue('07:00');

    await userEvent.selectOptions(end, '22:00');
    expect(screen.getAllByText('Pick an end time other than the start time.')).not.toHaveLength(0);
    expect(save()).toBeDisabled();
    await userEvent.selectOptions(end, '06:30');
    expect(save()).toBeEnabled();
    await userEvent.click(save());
    expect(http.post).toHaveBeenCalledWith('/api/settings', {
      led_night_enabled: true,
      led_night_end: '06:30',
    });
  });

  it('has no night switch for an older Hub, which does not know the window', async () => {
    renderScreen(fakeHub().http);
    expect(await screen.findByRole('switch', { name: /Blink/ })).toBeInTheDocument();
    expect(screen.queryByRole('switch', { name: /Off at night/ })).toBeNull();
  });

  it('locks the form while the Hub saves it', async () => {
    const { http } = fakeHub();
    let answer!: (value: unknown) => void;
    http.post.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    renderScreen(http);
    const name = await screen.findByRole('textbox', { name: 'Hub name' });
    await userEvent.type(name, ' 2');
    await userEvent.click(save());

    for (const field of [
      name,
      screen.getByRole('combobox', { name: 'Time zone' }),
      screen.getByRole('button', { name: 'Use this device’s time zone' }),
      screen.getByRole('textbox', { name: 'Time server' }),
      screen.getByRole('radio', { name: 'Amber' }),
    ]) {
      expect(field).toBeDisabled();
    }
    answer({ ...hubSettingsFixture, hub_name: 'Test Hub 2' });
    await waitFor(() => expect(name).toBeEnabled());
  });

  it('shows the installed version and what the Hub offers, with a link to Updates', async () => {
    const { http } = fakeHub();
    const update = new HubUpdate(
      mockHubHttp(
        async () => ({
          current_version: '4.0.0',
          remote_version: '4.1.0',
          update_available: true,
          update_state: 'idle',
        }),
        async () => ({}),
      ),
      new LocalStorageStore(null),
      { show: vi.fn() },
    );
    await update.read();
    render(HubScreen, {
      props: { http, hub: configHub(), update },
      context: routerContext(createRouter()),
    });
    const row = await screen.findByRole('link', { name: /4\.0\.0 installed/ });
    expect(row).toHaveAttribute('href', '#/settings/updates');
    expect(row).toHaveTextContent('Version 4.1.0 is available.');
    update.status = {
      ...update.status,
      update_rolled_back: { version: '4.1.0', to: '4.0.0', reason: 'starts' },
    };
    await waitFor(() => expect(row).toHaveTextContent(/Version 4\.1\.0 did not work: back to 4/));
    expect(screen.queryByRole('button', { name: /Install|Check/ })).toBeNull();
    expect(screen.queryByRole('textbox', { name: 'Address' })).toBeNull();
  });

  it('keeps the input when the Hub refuses, with its message', async () => {
    const { http } = fakeHub();
    http.post.mockRejectedValueOnce(
      new HubError('http', 'Could not save the settings (flash full?)', { status: 500 }),
    );
    renderScreen(http);
    const ntp = await screen.findByRole('textbox', { name: 'Time server' });
    await userEvent.type(ntp, 'time.example');
    await userEvent.click(save());
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe(
        'The Hub did not save the settings: Could not save the settings (flash full?)',
      ),
    );
    expect(ntp).toHaveValue('time.example');
    expect(save()).toBeEnabled();
  });

  it('shows the first problem and keeps Save off until it is fixed', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    const name = await screen.findByRole('textbox', { name: 'Hub name' });
    await userEvent.clear(name);
    expect(screen.getAllByText('Enter a name for the Hub.')).toHaveLength(2);
    expect(save()).toBeDisabled();
    await userEvent.type(name, 'Den');
    expect(screen.queryByText('Enter a name for the Hub.')).toBeNull();
    expect(save()).toBeEnabled();
  });

  it('keeps a zone set elsewhere, and takes this device’s zone on request', async () => {
    const { http } = fakeHub({ ...hubSettingsFixture, timezone: 'CET-1CEST,M3.5.0,M10.5.0/3' });
    vi.spyOn(Intl.DateTimeFormat.prototype, 'resolvedOptions').mockReturnValue({
      timeZone: 'Europe/Paris',
    } as Intl.ResolvedDateTimeFormatOptions);
    renderScreen(http);
    const zone = await screen.findByRole('combobox', { name: 'Time zone' });
    expect(zone).toHaveDisplayValue('Set elsewhere: CET-1CEST,M3.5.0,M10.5.0/3');

    await userEvent.click(screen.getByRole('button', { name: 'Use this device’s time zone' }));
    expect(zone).toHaveValue('Europe/Paris');
    expect(screen.getByText('This device is in Europe/Paris.')).toBeInTheDocument();
    await userEvent.click(save());
    expect(http.post).toHaveBeenCalledWith('/api/settings', { timezone: 'Europe/Paris' });
  });

  it('restarts the Hub after a confirmation', async () => {
    const { http } = fakeHub();
    renderScreen(http);
    await userEvent.click(await screen.findByRole('button', { name: 'Restart' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Restart the Hub?' });
    expect(http.post).not.toHaveBeenCalled();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Restart' }));
    expect(http.post).toHaveBeenCalledWith('/api/system-action', { action: 'reboot' });
    expect(appSnackbar().current?.message).toBe(
      'The Hub is restarting: the app reconnects by itself.',
    );
  });

  it('says when the settings cannot be read, and reads them again on Retry', async () => {
    const { http } = fakeHub();
    http.get.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    renderScreen(http);
    expect(
      await screen.findByText('The Hub settings could not be read: Cannot reach the Hub'),
    ).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(await screen.findByRole('textbox', { name: 'Hub name' })).toHaveValue('Test Hub');
  });

  describe('a change made on the Hub (UI_INVENTORY 19.04)', () => {
    async function typed(hub = configHub()) {
      const { http, stored } = fakeHub();
      renderScreen(http, hub);
      const name = await screen.findByRole('textbox', { name: 'Hub name' });
      return { http, stored, hub, name };
    }

    it('shows the new values at once while nothing was changed here', async () => {
      const { stored, hub, name } = await typed();

      stored.hub_name = 'Den';
      hub.push('settings');

      await waitFor(() => expect(name).toHaveValue('Den'));
      expect(screen.queryByText('The Hub settings changed elsewhere.')).toBeNull();
    });

    it('keeps what is typed while the change is read, then reads it again once saved', async () => {
      const { http, stored, hub, name } = await typed();
      const release = holdNextCall(http.get);
      stored.ntp_server = 'time.example.net';
      hub.push('settings');

      await userEvent.click(name);
      await userEvent.clear(name);
      await userEvent.type(name, 'Den');
      release();

      await http.get.mock.results[1]!.value;
      await tick();
      expect(name).toHaveValue('Den');
      expect(await screen.findByText('The Hub settings changed elsewhere.')).toBeInTheDocument();
      expect(name).toHaveFocus();
      expect(screen.getByRole('textbox', { name: 'Time server' })).not.toHaveValue(
        'time.example.net',
      );

      await userEvent.click(save());
      // Saved: the form is clean, and the waiting change is read with what was saved.
      await waitFor(() =>
        expect(screen.getByRole('textbox', { name: 'Time server' })).toHaveValue(
          'time.example.net',
        ),
      );
      expect(name).toHaveValue('Den');
      expect(screen.queryByText('The Hub settings changed elsewhere.')).toBeNull();
    });
  });
});
