import eyeSlash from '@phosphor-icons/core/assets/regular/eye-slash.svg?raw';
import lightbulb from '@phosphor-icons/core/assets/regular/lightbulb.svg?raw';
import television from '@phosphor-icons/core/assets/regular/television.svg?raw';
import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { phosphorPaths } from '../../lib/icons/phosphor';
import { routerContext } from '../../lib/router/context';
import { createRouter } from '../../lib/router/router.svelte';
import { HubError } from '../../lib/services/http';
import type { UserRole } from '../../lib/services/types';
import { inventoryFixture } from '../../test/fixtures/inventory';
import { devicesTab } from '../../test/harness/devices-tab.svelte';
import DevicesScreen from './DevicesScreen.svelte';

function renderScreen(tab = devicesTab(), role: UserRole = 'admin') {
  const router = createRouter();
  render(DevicesScreen, {
    props: { inventory: tab.inventory, hub: tab.hub, sender: tab.sender, session: { role } },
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

    expect(await screen.findByText(/All devices are hidden from this tab/)).toBeTruthy();
    expect(screen.queryByRole('searchbox')).toBeNull();
  });

  it('says so when the Hub has no device, and offers to add one', async () => {
    renderScreen(devicesTab([]));

    expect(await screen.findByText('There are no devices on this Hub yet.')).toBeTruthy();
    expect(screen.getByRole('link', { name: 'Add device' })).toHaveAttribute(
      'href',
      '#/devices/new',
    );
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

    await userEvent.type(screen.getByRole('searchbox'), 'zzz');

    expect(screen.getByText('No device or command matches "zzz".')).toBeTruthy();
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
});
