import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { flushSync } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import * as clipboard from '../../../lib/components/clipboard';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { formatDate } from '../../../lib/i18n/index.svelte';
import type { HaBridgeStatus } from '../../../lib/services/ha-bridge';
import { HubError } from '../../../lib/services/http';
import type { HaBridgeEvent, UserRole } from '../../../lib/services/types';
import {
  haBridgeConnectedFixture,
  haBridgeEmptyFixture,
  haBridgeLeftFixture,
} from '../../../test/fixtures/haBridge';
import { mockHubHttp } from '../../../test/mock-hub-http';
import HaBridgeSection from './HaBridgeSection.svelte';

function renderSection(options: {
  haBridge?: HaBridgeEvent | null;
  role?: UserRole | null;
  getBridge?: () => Promise<HaBridgeStatus>;
  postForget?: () => Promise<unknown>;
}) {
  const http = mockHubHttp(
    async (path) => {
      if (path === '/api/ha-bridge') {
        if (options.getBridge) return options.getBridge();
        return {
          connected: haBridgeConnectedFixture.connected,
          instance: haBridgeConnectedFixture.instance,
          name: haBridgeConnectedFixture.name,
          since: haBridgeConnectedFixture.since,
          devices: haBridgeConnectedFixture.devices,
          notExported: haBridgeConnectedFixture.notExported,
        };
      }
      throw new HubError('http', 'not here', { status: 404 });
    },
    async (path) => {
      if (path === '/api/ha-bridge/forget') {
        return options.postForget ? options.postForget() : { ok: true, removed: 9, kept: 3 };
      }
      throw new HubError('http', 'not here', { status: 404 });
    },
  );
  const hub = $state<{ haBridge: HaBridgeEvent | null }>({
    haBridge: options.haBridge === undefined ? haBridgeConnectedFixture : options.haBridge,
  });
  const session = $state<{ role: UserRole | null }>({
    role: options.role === undefined ? 'admin' : options.role,
  });
  render(HaBridgeSection, { props: { http, hub, session } });
  return { http, hub, session };
}

afterEach(() => {
  appSnackbar().clear();
  vi.restoreAllMocks();
});

describe('HaBridgeSection', () => {
  it('shows the connected instance, since time, devices and not exported count', () => {
    const { http } = renderSection({ haBridge: haBridgeConnectedFixture });
    const expectedTime = formatDate(haBridgeConnectedFixture.since * 1000, {
      dateStyle: 'medium',
      timeStyle: 'short',
    });

    expect(http.get).not.toHaveBeenCalled();
    expect(screen.getByText('Connected')).toBeVisible();
    expect(screen.getByText('Connected').closest('[data-tone]')).toHaveAttribute(
      'data-tone',
      'live',
    );
    expect(screen.getByText(`Connected since ${expectedTime}`)).toBeVisible();
    expect(screen.getByText('Home')).toBeVisible();
    expect(screen.getByText(haBridgeConnectedFixture.instance)).toBeVisible();
    expect(screen.getByText('12 devices')).toBeVisible();
    expect(screen.getByText('1 no longer exported')).toBeVisible();
    expect(screen.queryByText(/No Home Assistant instance is linked/)).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Forget instance' })).toBeVisible();
  });

  it('shows a disconnected stored instance with its left time', () => {
    renderSection({ haBridge: haBridgeLeftFixture });
    const expectedTime = formatDate(haBridgeLeftFixture.since * 1000, {
      dateStyle: 'medium',
      timeStyle: 'short',
    });

    expect(screen.getByText('Not connected')).toBeVisible();
    expect(screen.getByText('Not connected').closest('[data-tone]')).toHaveAttribute(
      'data-tone',
      'attention',
    );
    expect(screen.getByText(`Left at ${expectedTime}`)).toBeVisible();
    expect(screen.getByText('Home')).toBeVisible();
    expect(screen.getByText(haBridgeLeftFixture.instance)).toBeVisible();
    expect(screen.queryByText(/No Home Assistant instance is linked/)).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Forget instance' })).toBeVisible();
  });

  it('explains how to link when no instance is stored and hides Forget', () => {
    renderSection({ haBridge: haBridgeEmptyFixture });

    expect(screen.getByText('Not connected')).toBeVisible();
    expect(screen.getByText('Not connected').closest('[data-tone]')).toHaveAttribute(
      'data-tone',
      'inactive',
    );
    expect(screen.getByText('None linked')).toBeVisible();
    expect(screen.getByText(/No Home Assistant instance is linked/)).toBeVisible();
    expect(screen.getByText(/access token with the Administrator role/)).toBeVisible();
    expect(screen.getByText(/Harmony-NG integration/)).toBeVisible();
    expect(screen.getByText('0 devices')).toBeVisible();
    expect(screen.queryByText(/no longer exported/)).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Forget instance' })).not.toBeInTheDocument();
  });

  it('shows nothing for since when since is null', () => {
    renderSection({
      haBridge: { ...haBridgeConnectedFixture, since: null },
    });

    expect(screen.getByText('Connected')).toBeVisible();
    expect(screen.queryByText(/Connected since/)).not.toBeInTheDocument();
    expect(screen.queryByText(/Left at/)).not.toBeInTheDocument();
  });

  it('hides the not exported line when every device is still exported', () => {
    renderSection({
      haBridge: { ...haBridgeConnectedFixture, devices: 1, notExported: 0 },
    });

    expect(screen.getByText('1 device')).toBeVisible();
    expect(screen.queryByText(/no longer exported/)).not.toBeInTheDocument();
  });

  it('keeps kept devices visible after no instance is stored', () => {
    renderSection({
      haBridge: { ...haBridgeEmptyFixture, devices: 3, notExported: 3 },
    });

    expect(screen.getByText('None linked')).toBeVisible();
    expect(screen.getByText('3 devices')).toBeVisible();
    expect(screen.getByText('3 no longer exported')).toBeVisible();
    expect(screen.queryByRole('button', { name: 'Forget instance' })).not.toBeInTheDocument();
  });

  it('reads GET /api/ha-bridge once when the snapshot has not given it yet', async () => {
    const { http } = renderSection({ haBridge: null });

    expect(await screen.findByText('Home')).toBeVisible();
    expect(http.get).toHaveBeenCalledTimes(1);
    expect(http.get).toHaveBeenCalledWith('/api/ha-bridge');
  });

  it('replaces the GET value once a live ha_bridge event arrives', async () => {
    const { http, hub } = renderSection({ haBridge: null });

    expect(await screen.findByText('12 devices')).toBeVisible();
    expect(screen.getByText('Connected')).toBeVisible();
    expect(http.get).toHaveBeenCalledTimes(1);

    hub.haBridge = { ...haBridgeLeftFixture, devices: 5, notExported: 2 };
    flushSync();

    expect(screen.getByText('Not connected')).toBeVisible();
    expect(screen.getByText('5 devices')).toBeVisible();
    expect(screen.getByText('2 no longer exported')).toBeVisible();
    expect(screen.queryByText('12 devices')).not.toBeInTheDocument();
    expect(http.get).toHaveBeenCalledTimes(1);
  });

  it('shows a retry banner when the initial GET fails', async () => {
    let calls = 0;
    const { http } = renderSection({
      haBridge: null,
      getBridge: async () => {
        calls += 1;
        if (calls === 1) throw new HubError('http', 'bridge unavailable', { status: 503 });
        return {
          connected: true,
          instance: haBridgeConnectedFixture.instance,
          name: 'Home',
          since: haBridgeConnectedFixture.since,
          devices: 4,
          notExported: 0,
        };
      },
    });

    expect(
      await screen.findByText('The Hub did not send the bridge status: bridge unavailable'),
    ).toBeVisible();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(await screen.findByText('4 devices')).toBeVisible();
    expect(http.get).toHaveBeenCalledTimes(2);
  });

  it('updates live from ha_bridge changes without fetching again', () => {
    const { http, hub } = renderSection({ haBridge: haBridgeConnectedFixture });

    expect(screen.getByText('Connected')).toBeVisible();
    hub.haBridge = haBridgeLeftFixture;
    flushSync();

    expect(screen.getByText('Not connected')).toBeVisible();
    expect(screen.getByText(/Left at /)).toBeVisible();
    expect(http.get).not.toHaveBeenCalled();

    hub.haBridge = haBridgeEmptyFixture;
    flushSync();

    expect(screen.getByText('None linked')).toBeVisible();
    expect(screen.queryByRole('button', { name: 'Forget instance' })).not.toBeInTheDocument();
  });

  it('copies the instance ID and reports the result', async () => {
    const copySpy = vi.spyOn(clipboard, 'copyText').mockResolvedValueOnce(true);
    renderSection({ haBridge: haBridgeConnectedFixture });

    await userEvent.click(screen.getByRole('button', { name: 'Copy instance ID' }));
    expect(copySpy).toHaveBeenCalledWith(haBridgeConnectedFixture.instance);
    expect(appSnackbar().current?.message).toBe('Copied.');

    appSnackbar().clear();
    copySpy.mockResolvedValueOnce(false);
    await userEvent.click(screen.getByRole('button', { name: 'Copy instance ID' }));
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe('Could not copy: select the text and copy it.'),
    );
  });

  it('renders instance names as plain text, not HTML', () => {
    const name = '<b>Living room</b>';
    renderSection({
      haBridge: { ...haBridgeConnectedFixture, name },
    });

    expect(screen.getByText(name)).toBeVisible();
    expect(document.querySelector('b')).toBeNull();
  });

  it('hides Forget instance for the user role', () => {
    renderSection({ haBridge: haBridgeConnectedFixture, role: 'user' });

    expect(screen.getByText('Connected')).toBeVisible();
    expect(screen.getByText('Home')).toBeVisible();
    expect(screen.queryByRole('button', { name: 'Forget instance' })).not.toBeInTheDocument();
  });

  it('asks before forgetting, sends nothing on cancel, and waits for the event on confirm', async () => {
    const { http, hub } = renderSection({
      haBridge: haBridgeConnectedFixture,
      postForget: async () => ({ ok: true, removed: 9, kept: 3 }),
    });

    await userEvent.click(screen.getByRole('button', { name: 'Forget instance' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Forget Home Assistant instance?' });
    expect(dialog).toHaveTextContent(/no longer exported/);
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(screen.queryByRole('alertdialog')).not.toBeInTheDocument();
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.click(screen.getByRole('button', { name: 'Forget instance' }));
    const confirmDialog = screen.getByRole('alertdialog', {
      name: 'Forget Home Assistant instance?',
    });
    await userEvent.click(within(confirmDialog).getByRole('button', { name: 'Forget instance' }));

    expect(http.post).toHaveBeenCalledWith('/api/ha-bridge/forget', {});
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe('Instance forgotten: 9 removed, 3 kept.'),
    );
    // Still shows the stored instance until the Hub pushes the `ha_bridge` event.
    expect(screen.getByText('Home')).toBeVisible();
    expect(screen.getByRole('button', { name: 'Forget instance' })).toBeVisible();

    hub.haBridge = { ...haBridgeEmptyFixture, devices: 3, notExported: 3 };
    flushSync();

    expect(screen.getByText('None linked')).toBeVisible();
    expect(screen.getByText('3 devices')).toBeVisible();
    expect(screen.getByText('3 no longer exported')).toBeVisible();
    expect(screen.queryByRole('button', { name: 'Forget instance' })).not.toBeInTheDocument();
  });

  it('shows the Hub error text when forgetting fails', async () => {
    const { http } = renderSection({
      haBridge: haBridgeConnectedFixture,
      postForget: async () => {
        throw new HubError('http', 'catalog being applied', { status: 409 });
      },
    });

    await userEvent.click(screen.getByRole('button', { name: 'Forget instance' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Forget Home Assistant instance?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Forget instance' }));

    expect(http.post).toHaveBeenCalledWith('/api/ha-bridge/forget', {});
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe('Not forgotten: catalog being applied'),
    );
    expect(screen.getByText('Home')).toBeVisible();
    expect(screen.getByRole('button', { name: 'Forget instance' })).toBeEnabled();
  });
});
