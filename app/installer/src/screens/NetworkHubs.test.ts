import { render, screen, within } from '@testing-library/svelte';
import { setLocale } from '@ui/lib/i18n/index.svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import type { FoundHub } from '../lib/backend';
import { Install } from '../lib/install.svelte';
import { fakeBackend, LIVING_ROOM, READY, STOCK_HUB } from '../test/fake-backend';
import NetworkHubs from './NetworkHubs.svelte';

async function show(hubs: FoundHub[], setup = READY) {
  const backend = fakeBackend(setup, hubs);
  const install = new Install(backend);
  await install.load();
  render(NetworkHubs, { install });
  await vi.waitFor(() => expect(install.searching).toBe(false));
  await tick();
  return { backend, install };
}

describe('NetworkHubs', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  it('lists each Hub with what it runs and its way in', async () => {
    const { backend } = await show([LIVING_ROOM, STOCK_HUB]);
    const list = screen.getByRole('list', { name: 'Hubs on your network' });
    const [ng, stock] = within(list).getAllByRole('listitem');
    expect(ng).toHaveTextContent('Living Room');
    expect(ng).toHaveTextContent('Harmony-NG 4.1.0 · 192.0.2.10');
    expect(stock).toHaveTextContent('Harmony Hub');
    expect(stock).toHaveTextContent('Original firmware 4.15.600 · 192.0.2.20');

    await userEvent.click(
      within(ng).getByRole('button', { name: 'Update Living Room over the network' }),
    );
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: '192.0.2.10', startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
    expect(within(ng).getByRole('button', { name: /Update/ })).toHaveTextContent(
      'Update over the network',
    );
    expect(
      within(stock).getByRole('button', { name: 'Install Harmony-NG on Harmony Hub' }),
    ).toHaveTextContent('Install');
  });

  it('installs a stock Hub at its address', async () => {
    const { backend } = await show([STOCK_HUB]);
    await userEvent.click(
      screen.getByRole('button', { name: 'Install Harmony-NG on Harmony Hub' }),
    );
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: '192.0.2.20', startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
  });

  it('leaves a version out when the Hub gives none', async () => {
    await show([
      { ...LIVING_ROOM, version: undefined },
      { ...STOCK_HUB, version: undefined },
    ]);
    // As rendered, not normalised: no gap where the version would be.
    const [ng, stock] = screen.getAllByRole('listitem').map((row) => row.textContent);
    expect(ng).toContain('Harmony-NG · 192.0.2.10');
    expect(stock).toContain('Original firmware · 192.0.2.20');
  });

  it('shows a name from the network as text', async () => {
    await show([{ ...LIVING_ROOM, name: '<b>Den</b>' }]);
    expect(screen.getByText('<b>Den</b>')).toBeInTheDocument();
  });

  it('says when nothing answered, and searches again when asked', async () => {
    const { backend, install } = await show([]);
    expect(screen.queryByRole('list')).not.toBeInTheDocument();
    expect(screen.getByRole('status')).toHaveTextContent('No Hub answered on your network.');
    backend.discover.mockResolvedValueOnce([LIVING_ROOM]);
    await userEvent.click(screen.getByRole('button', { name: 'Search again' }));
    await vi.waitFor(() => expect(install.hubs).toEqual([LIVING_ROOM]));
    expect(await screen.findByRole('listitem')).toHaveTextContent('Living Room');
    expect(screen.getByRole('status')).toHaveTextContent('');
  });

  it('says a search is under way and offers no second one meanwhile', async () => {
    const backend = fakeBackend();
    backend.discover.mockReturnValue(new Promise(() => {}));
    const install = new Install(backend);
    await install.load();
    render(NetworkHubs, { install });
    await tick();
    expect(screen.getByRole('status')).toHaveTextContent('Looking for Hubs on your network…');
    expect(screen.getByRole('button', { name: 'Search again' })).toBeDisabled();
  });

  it('shows nothing when no search could start, and no way in while the install cannot start', async () => {
    await show([LIVING_ROOM], { ...READY, python: { status: 'missing' } });
    expect(screen.queryByRole('heading', { name: 'Hubs on your network' })).not.toBeInTheDocument();
    const backend = fakeBackend(READY, [LIVING_ROOM]);
    const install = new Install(backend);
    await install.load();
    await vi.waitFor(() => expect(install.hubs).not.toBeNull());
    install.starting = true;
    render(NetworkHubs, { install });
    await tick();
    expect(
      screen.getByRole('button', { name: 'Update Living Room over the network' }),
    ).toBeDisabled();
  });

  it('starts at an address typed in, for a Hub the search does not reach (#803)', async () => {
    const { backend } = await show([]);
    const field = screen.getByLabelText('Hub not in the list? Its IP address');
    const use = screen.getByRole('button', { name: 'Use this address' });
    expect(use).toBeDisabled();

    await userEvent.type(field, '10.0.20.5 bad');
    await userEvent.click(use);
    expect(screen.getByText(/Enter an IP address such as/)).toBeInTheDocument();
    expect(backend.start).not.toHaveBeenCalled();
    await userEvent.type(field, '{Backspace}');
    expect(screen.queryByText(/Enter an IP address such as/)).not.toBeInTheDocument();

    await userEvent.clear(field);
    await userEvent.type(field, 'hub.example.lan.{Enter}');
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      {
        device: 'hub',
        hubIp: 'hub.example.lan.',
        startFresh: false,
        skipBackup: false,
        ubootNg: false,
      },
      expect.any(Function),
    );

    await userEvent.clear(field);
    await userEvent.type(field, ' 10.0.20.5 {Enter}');
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: '10.0.20.5', startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
  });

  it('speaks the window’s language', async () => {
    await setLocale('fr');
    await show([LIVING_ROOM]);
    expect(screen.getByRole('heading', { name: 'Hubs sur votre réseau' })).toBeInTheDocument();
    expect(
      screen.getByRole('button', { name: 'Mettre à jour Living Room par le réseau' }),
    ).toBeInTheDocument();
  });
});
