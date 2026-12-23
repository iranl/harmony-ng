import eyeSlash from '@phosphor-icons/core/assets/regular/eye-slash.svg?raw';
import lightbulb from '@phosphor-icons/core/assets/regular/lightbulb.svg?raw';
import television from '@phosphor-icons/core/assets/regular/television.svg?raw';
import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { phosphorPaths } from '../../lib/icons/phosphor';
import { routerContext } from '../../lib/router/context';
import { createRouter } from '../../lib/router/router.svelte';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import type { UserRole } from '../../lib/services/types';
import { inventoryFixture } from '../../test/fixtures/inventory';
import { devicesTab } from '../../test/harness/devices-tab.svelte';
import DevicesScreen from './DevicesScreen.svelte';

function renderScreen(tab = devicesTab(), role: UserRole = 'admin') {
  const router = createRouter();
  render(DevicesScreen, {
    props: {
      http: tab.http as unknown as HubHttpClient,
      inventory: tab.inventory,
      hub: tab.hub,
      sender: tab.sender,
      session: { role },
      snackbar: tab.snackbar,
    },
    context: routerContext(router),
  });
  return { ...tab, router };
}

const deviceList = () => screen.findByRole('list', { name: 'Devices' });

describe('DevicesScreen', () => {
  it('lists each shown device with its icon, model, commands, transport and state', async () => {
    renderScreen();

    const rows = within(await deviceList()).getAllByRole('link');
    expect(rows.map((row) => row.textContent?.replace(/\s+/g, ' ').trim())).toEqual([
      'TV On · HDMI 1 · Example Panel-1 · 3 commands IR',
      'Media Player State unknown · Example Stream-1 · 2 commands Bluetooth',
      'Receiver Example AV-1 · 2 commands Network · IR',
      'Lamp 1 command Home Assistant',
      'Hidden devices (1)',
    ]);
    expect(rows[0]).toHaveAttribute('href', '#/devices/2001');
    // The stored keyword's icon, as the remote draws it: a TV, then a light for Home Assistant.
    const firstPath = (row: HTMLElement) => row.querySelector('svg path')?.getAttribute('d');
    expect(firstPath(rows[0])).toBe(phosphorPaths(television)[0]);
    expect(firstPath(rows[3])).toBe(phosphorPaths(lightbulb)[0]);
  });

  it('leaves out the device hidden from the Devices tab', async () => {
    renderScreen();

    expect(within(await deviceList()).queryByText('Projector')).toBeNull();
  });

  it('ends the list with a row to the hidden devices, for every role, but not in search results', async () => {
    renderScreen(devicesTab(), 'user');

    const row = within(await deviceList()).getByRole('link', { name: 'Hidden devices (1)' });
    expect(row).toHaveAttribute('href', '#/devices/hidden');

    await userEvent.type(screen.getByRole('searchbox'), 'TV');
    expect(screen.queryByRole('link', { name: /Hidden devices/ })).toBeNull();
  });

  it('has no such row when no device is hidden', async () => {
    renderScreen(devicesTab(inventoryFixture.devices.filter((d) => !d.hideInDevicesTab)));
    await deviceList();

    expect(screen.queryByRole('link', { name: /Hidden devices/ })).toBeNull();
  });

  it('marks a device hidden on the remote with an eye-slash pill, and no other', async () => {
    renderScreen(
      devicesTab(
        inventoryFixture.devices.map((d) =>
          d.name === 'Receiver' ? { ...d, hideOnRemote: true } : d,
        ),
      ),
    );

    const rows = within(await deviceList()).getAllByRole('link');
    const receiver = rows.find((row) => row.textContent?.includes('Receiver'));
    const pill = within(receiver!).getByText('Hidden on remote');
    expect(pill.querySelector('svg path')?.getAttribute('d')).toBe(phosphorPaths(eyeSlash)[0]);
    expect(rows.filter((row) => row.textContent?.includes('Hidden on remote'))).toHaveLength(1);
  });

  it('says so when every device is hidden', async () => {
    renderScreen(
      devicesTab(inventoryFixture.devices.map((d) => ({ ...d, hideInDevicesTab: true }))),
    );

    expect(
      await screen.findByText(/All devices are hidden from this tab. Clear "Hide in Devices" in/),
    ).toBeTruthy();
    expect(screen.getByRole('link', { name: 'Hidden devices (5)' })).toHaveAttribute(
      'href',
      '#/devices/hidden',
    );
    expect(screen.queryByRole('searchbox')).toBeNull();
  });

  it('says so when the Hub has no device, and offers to add one', async () => {
    renderScreen(devicesTab([]));

    expect(await screen.findByText('There are no devices on this Hub yet.')).toBeTruthy();
    expect(screen.getByRole('link', { name: 'Add device' })).toHaveAttribute(
      'href',
      '#/devices/new',
    );
    expect(screen.queryByRole('link', { name: /Hidden devices/ })).toBeNull();
  });

  it('opens the device wizard from the round "+"', async () => {
    const { router } = renderScreen();
    const navigate = vi.spyOn(router, 'navigate').mockResolvedValue();

    await userEvent.click(screen.getByRole('button', { name: 'Add device' }));
    expect(navigate).toHaveBeenCalledWith('/devices/new');
  });

  it('offers the user role no way to add a device, which the Hub would refuse', async () => {
    renderScreen(devicesTab([]), 'user');

    expect(await screen.findByText('There are no devices on this Hub yet.')).toBeTruthy();
    expect(screen.queryByRole('button', { name: 'Add device' })).toBeNull();
    expect(screen.queryByRole('link', { name: 'Add device' })).toBeNull();
  });

  it('says why the list could not be read, and reads it again on Retry', async () => {
    const tab = devicesTab();
    tab.inventoryHttp.get.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    renderScreen(tab);

    expect(
      await screen.findByText('The devices could not be read from the Hub: Cannot reach the Hub'),
    ).toBeTruthy();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));

    expect(await deviceList()).toBeTruthy();
  });

  it('finds devices and commands, and sends a command found without leaving the list', async () => {
    const { http } = renderScreen();
    await deviceList();

    await userEvent.type(
      screen.getByRole('searchbox', { name: 'Search devices and commands' }),
      'hdmi',
    );

    expect(screen.queryByRole('list', { name: 'Devices' })).toBeNull();
    const commands = screen.getByRole('list', { name: 'Commands' });
    const row = within(commands).getByRole('button', { name: /Input HDMI 1/ });
    expect(row).toHaveTextContent('TV');
    await userEvent.click(row);

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '2001',
      command: 'Input HDMI 1',
      live: true,
    });
    expect(await screen.findByText('Sent Input HDMI 1 to TV')).toBeTruthy();
  });

  it('keeps the search being typed, and its focus, while the Hub’s list is read again (UI_INVENTORY 19.04)', async () => {
    const { hub, inventoryHttp } = renderScreen();
    await deviceList();
    const search = screen.getByRole('searchbox', { name: 'Search devices and commands' });
    await userEvent.type(search, 'hd');

    hub.changeDevices();
    await waitFor(() => expect(inventoryHttp.get).toHaveBeenCalledTimes(2));
    await userEvent.type(search, 'mi');

    expect(search).toHaveValue('hdmi');
    expect(search).toHaveFocus();
    expect(
      within(screen.getByRole('list', { name: 'Commands' })).getByRole('button', {
        name: /Input HDMI 1/,
      }),
    ).toBeTruthy();
  });

  it('keeps the commands of a hidden device out of the search', async () => {
    renderScreen();
    await deviceList();

    await userEvent.type(screen.getByRole('searchbox'), 'toggle');

    const commands = within(screen.getByRole('list', { name: 'Commands' })).getAllByRole('button');
    expect(commands.map((row) => row.textContent?.replace(/\s+/g, ' ').trim())).toEqual([
      'PowerToggle Media Player',
      'Toggle Lamp',
    ]);
  });

  it('says when nothing matches', async () => {
    renderScreen();
    await deviceList();

    await userEvent.type(screen.getByRole('searchbox'), 'projector');

    expect(screen.getByText('No device or command matches "projector".')).toBeTruthy();
    // It may be a hidden one: the way to them stays.
    expect(screen.getByRole('link', { name: 'Hidden devices (1)' })).toBeTruthy();
  });

  it('keeps the commands found but cannot send them while the Hub is out of reach', async () => {
    const tab = devicesTab();
    tab.hub.connection = 'unreachable';
    renderScreen(tab);
    await deviceList();

    await userEvent.type(screen.getByRole('searchbox'), 'hdmi');

    expect(screen.getByRole('button', { name: /Input HDMI 1/ })).toBeDisabled();
  });

  it('shows the states as unknown while the Hub is not connected', async () => {
    const tab = renderScreen();
    await deviceList();

    tab.hub.connection = 'connecting';

    const [tv] = within(await deviceList()).getAllByRole('link');
    await waitFor(() => expect(tv).toHaveTextContent('State unknown · Example Panel-1'));
  });

  it('lists a device whose id repeats once, and commands of one name apart', async () => {
    const [tv] = inventoryFixture.devices;
    const twice = { ...tv, commands: ['Mute', 'Mute'] };
    renderScreen(devicesTab([twice, { ...twice, name: 'Imported TV' }]));

    expect(within(await deviceList()).getAllByRole('link')).toHaveLength(1);
    await userEvent.type(screen.getByRole('searchbox'), 'mute');
    expect(
      within(screen.getByRole('list', { name: 'Commands' })).getAllByRole('button'),
    ).toHaveLength(2);
  });

  it('ends with the device tools, the capture monitor for administrators only', async () => {
    renderScreen();
    const tools = await screen.findByRole('list', { name: 'Tools' });
    expect(within(tools).getByRole('link', { name: /IR lab/ })).toHaveAttribute(
      'href',
      '#/devices/tools/ir-lab',
    );
    expect(within(tools).getByRole('link', { name: /Bluetooth keyboard/ })).toHaveAttribute(
      'href',
      '#/devices/tools/bt-keyboard',
    );
    expect(within(tools).getByRole('link', { name: /Capture monitor/ })).toHaveAttribute(
      'href',
      '#/devices/tools/capture',
    );

    await userEvent.type(screen.getByRole('searchbox'), 'TV');
    expect(screen.queryByRole('list', { name: 'Tools' })).toBeNull();
  });

  it('gives the user role the IR lab and the Bluetooth keyboard, not the capture monitor', async () => {
    renderScreen(devicesTab(), 'user');

    const tools = await screen.findByRole('list', { name: 'Tools' });
    expect(
      within(tools)
        .getAllByRole('link')
        .map((link) => link.textContent?.trim()),
    ).toEqual([expect.stringMatching(/^IR lab/), expect.stringMatching(/^Bluetooth keyboard/)]);
  });

  it('offers admins a Move up / Move down menu on each device row', async () => {
    renderScreen();
    await deviceList();

    expect(screen.getByRole('button', { name: 'More for TV' })).toBeTruthy();
    expect(screen.getByRole('button', { name: 'More for Lamp' })).toBeTruthy();
    // The rows stay links: the menu sits beside the row, not inside its action.
    expect(screen.getByRole('link', { name: /TV On/ })).toHaveAttribute('href', '#/devices/2001');
  });

  it('gives the user role no move menu', async () => {
    renderScreen(devicesTab(), 'user');
    await deviceList();

    expect(screen.queryByRole('button', { name: /More for/ })).toBeNull();
  });

  it('hides the move menu while searching', async () => {
    renderScreen();
    await deviceList();

    await userEvent.type(screen.getByRole('searchbox'), 'TV');

    expect(screen.queryByRole('button', { name: /More for/ })).toBeNull();
  });

  it('gives every row a chevron that navigates like the row itself', async () => {
    renderScreen();
    const list = await deviceList();

    const chevrons = list.querySelectorAll('a.row-chevron');
    expect(chevrons.length).toBe(4);
    expect(chevrons[0]).toHaveAttribute('href', '#/devices/2001');
    // The row's link is the accessible path: the chevron is a mouse affordance for it,
    // hidden from assistive technology and out of the tab order.
    expect(chevrons[0]).toHaveAttribute('aria-hidden', 'true');
    expect(chevrons[0]).toHaveAttribute('tabindex', '-1');
  });

  it('keeps the chevron on rows without the move menu', async () => {
    renderScreen(devicesTab(), 'user');
    const list = await deviceList();

    expect(screen.queryByRole('button', { name: /More for/ })).toBeNull();
    expect(list.querySelectorAll('a.row-chevron').length).toBe(4);
  });

  it('disables Move up on the first row and Move down on the last', async () => {
    renderScreen();
    await deviceList();

    await userEvent.click(screen.getByRole('button', { name: 'More for TV' }));
    expect(screen.getByRole('menuitem', { name: 'Move up' })).toBeDisabled();
    expect(screen.getByRole('menuitem', { name: 'Move down' })).toBeEnabled();
    await userEvent.click(screen.getByRole('button', { name: 'More for TV' }));

    await userEvent.click(screen.getByRole('button', { name: 'More for Lamp' }));
    expect(screen.getByRole('menuitem', { name: 'Move up' })).toBeEnabled();
    expect(screen.getByRole('menuitem', { name: 'Move down' })).toBeDisabled();
  });

  it('moves a device up, posting the full order including hidden devices', async () => {
    const { http } = renderScreen();
    await deviceList();

    await userEvent.click(screen.getByRole('button', { name: 'More for Media Player' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Move up' }));

    await waitFor(() =>
      expect(http.post).toHaveBeenCalledWith('/api/devices-reorder', {
        order: ['2002', '2001', '2003', '2004', '2005'],
      }),
    );
  });

  it('moves a device down past a hidden device, beside its shown neighbour, and reads the list again', async () => {
    const tab = devicesTab();
    const { http, inventoryHttp } = renderScreen(tab);
    await deviceList();
    expect(inventoryHttp.get).toHaveBeenCalledTimes(1);
    // The Hub stores the new order, so the read after the move returns it.
    inventoryHttp.get.mockImplementationOnce(async () => ({
      devices: ['2001', '2003', '2004', '2002', '2005'].map((id) =>
        inventoryFixture.devices.find((device) => device.id === id)!,
      ),
    }));

    await userEvent.click(screen.getByRole('button', { name: 'More for Media Player' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Move down' }));

    await waitFor(() =>
      expect(http.post).toHaveBeenCalledWith('/api/devices-reorder', {
        order: ['2001', '2003', '2004', '2002', '2005'],
      }),
    );
    await waitFor(() => expect(inventoryHttp.get).toHaveBeenCalledTimes(2));
    const rows = within(await deviceList()).getAllByRole('link');
    expect(rows.map((row) => row.textContent)).toEqual([
      expect.stringContaining('TV'),
      expect.stringContaining('Receiver'),
      expect.stringContaining('Media Player'),
      expect.stringContaining('Lamp'),
      expect.stringContaining('Hidden devices'),
    ]);
  });

  it('reports a refused move and reads the list again', async () => {
    const tab = devicesTab();
    tab.http.post.mockRejectedValueOnce(
      new HubError('http', 'Device set changed', { status: 400 }),
    );
    renderScreen(tab);
    await deviceList();
    expect(tab.inventoryHttp.get).toHaveBeenCalledTimes(1);

    await userEvent.click(screen.getByRole('button', { name: 'More for Media Player' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Move up' }));

    await waitFor(() =>
      expect(tab.snackbar.show).toHaveBeenCalledWith(
        'Could not move Media Player: Device set changed',
        {
          duration: 8000,
        },
      ),
    );
    await waitFor(() => expect(tab.inventoryHttp.get).toHaveBeenCalledTimes(2));
  });
});
