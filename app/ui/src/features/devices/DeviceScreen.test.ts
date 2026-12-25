import { fireEvent, render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { initRemoteLayout } from '../../lib/design/remote-layout.svelte';
import { Router } from '../../lib/router/router.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import type { Device, UserRole } from '../../lib/services/types';
import { deviceStateOnFixture } from '../../test/fixtures/deviceState';
import { haCombinedFixture, haLightsFixture } from '../../test/fixtures/haDevices';
import { remoteDevicesFixture } from '../../test/fixtures/remote';
import DeviceScreenHost from '../../test/harness/DeviceScreenHost.svelte';
import { devicesTab } from '../../test/harness/devices-tab.svelte';
import type { WindowSizeClass } from '../shell/window-size.svelte';
import { DEFAULT_GAP_MS } from './tools/command-run.svelte';

function renderDevice(
  hash: string,
  { role = 'user', tab = devicesTab(), size = 'compact' } = {} as {
    role?: UserRole;
    tab?: ReturnType<typeof devicesTab>;
    size?: WindowSizeClass;
  },
) {
  window.history.replaceState(null, '', hash);
  const id = /#\/devices\/([^/]+)/.exec(hash)![1];
  const { rerender } = render(DeviceScreenHost, {
    params: { id },
    inventory: tab.inventory,
    hub: tab.hub,
    session: { role },
    sender: tab.sender,
    http: tab.http as unknown as HubHttpClient,
    windowSize: { current: size, destroy: () => {} },
  });
  return { ...tab, rerender };
}

const commandList = () => screen.findByRole('list', { name: 'Commands' });

afterEach(() => {
  vi.useRealTimers();
  vi.restoreAllMocks();
  window.history.replaceState(null, '', '#/');
});

describe('DeviceScreen', () => {
  it('shows how the device is controlled, its maker and model, and switches to another', async () => {
    const navigate = vi.spyOn(Router.prototype, 'navigate');
    renderDevice('#/devices/2001/commands');

    expect(await screen.findByText('IR · Example · Panel-1')).toBeVisible();
    const select = screen.getByRole('combobox', { name: 'Device' });
    expect(select).toHaveValue('2001');
    // The Devices tab's devices: the projector is hidden there.
    expect(
      within(select)
        .getAllByRole('option')
        .map((option) => option.textContent),
    ).toEqual(['TV', 'Media Player', 'Receiver', 'Lamp']);

    await userEvent.selectOptions(select, '2004');
    // The same tab of the other device, as a page of its own. The shell leaves the focus on the
    // field, so the arrows of a closed select go on through the devices.
    expect(navigate).toHaveBeenCalledWith('/devices/2004/commands', { keepFocus: true });
  });

  it.each([255, 256])('says what a remote shows of a device of %i commands', async (count) => {
    const commands = Array.from({ length: count }, (_, n) => ({ name: `C${n}`, keyCode: 'x' }));
    renderDevice('#/devices/3096/commands', {
      tab: devicesTab([{ id: '3096', name: 'Big', type: 'IR', commands }]),
    });
    await commandList();
    const notice = /^Big has 256 commands\. .* shows only the first 255, unless you choose/;
    if (count > 255) expect(await screen.findByText(notice)).toBeVisible();
    else expect(document.querySelector('.banner')).toBeNull();
  });

  it('lists a hidden device while it is the one shown', async () => {
    renderDevice('#/devices/2003');
    const select = await screen.findByRole('combobox', { name: 'Device' });
    expect(
      within(select)
        .getAllByRole('option')
        .map((option) => option.textContent),
    ).toContain('Projector');
    expect(screen.getByText('IR · Example · Beam-1')).toBeVisible();
  });

  it('shows a Home Assistant command by its label and control, and sends no slider without a value', async () => {
    const { http } = renderDevice('#/devices/21/commands', {
      tab: devicesTab([haLightsFixture, haCombinedFixture]),
    });
    const rows = within(await commandList()).getAllByRole('button');
    expect(rows.map((row) => row.textContent?.replace(/\s+/g, ' ').trim())).toEqual([
      'Toggle Switch',
      'Dim + Button',
      'Brightness Slider · Takes a value: sent from a remote key or an activity step that sets one.',
      'Scene Choice of options · Takes a value: sent from a remote key or an activity step that sets one.',
      'Colour A control this app cannot send yet.',
    ]);
    expect(rows[2]).toBeDisabled();
    expect(rows[4]).toBeDisabled();
    await userEvent.click(rows[0]);
    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '21',
      command: 'PowerToggle',
      transport: 'ha',
      live: true,
    });
    // The line says the command as it is shown.
    expect(await screen.findByText('Sent Toggle to Living lights')).toBeVisible();

    // The search finds it by its label too.
    await userEvent.type(screen.getByRole('searchbox', { name: 'Search commands' }), 'dim');
    expect(
      within(await commandList())
        .getAllByRole('button')
        .map((row) => row.textContent?.replace(/\s+/g, ' ').trim()),
    ).toEqual(['Dim + Button']);
  });

  it('shows a Combined device’s ha command as the command it points at', async () => {
    renderDevice('#/devices/30/commands', {
      tab: devicesTab([haLightsFixture, haCombinedFixture]),
    });
    const rows = within(await commandList()).getAllByRole('button');
    expect(rows.map((row) => row.textContent?.replace(/\s+/g, ' ').trim())).toEqual([
      'PowerOn IR',
      'Toggle Switch Home Assistant',
      'Brightness Slider · Takes a value: sent from a remote key or an activity step that sets one. Home Assistant',
    ]);
    expect(rows[1]).toBeEnabled();
    expect(rows[2]).toBeDisabled();
  });

  it('puts the device name and its power in the top bar', async () => {
    renderDevice('#/devices/2001');

    expect(await screen.findByRole('heading', { name: 'TV' })).toBeTruthy();
    await userEvent.click(screen.getByRole('button', { name: 'Power' }));
    const menu = screen.getByRole('menu', { name: 'Power' });
    expect(
      within(menu)
        .getAllByRole('menuitem')
        .map((item) => item.textContent),
    ).toEqual(['Turn on', 'Turn off']);
  });

  it('turns the device off with its own command, outside any activity', async () => {
    const { http } = renderDevice('#/devices/2001');
    await userEvent.click(await screen.findByRole('button', { name: 'Power' }));

    await userEvent.click(screen.getByRole('menuitem', { name: 'Turn off' }));

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '2001',
      command: 'PowerOff',
      live: true,
    });
  });

  it('makes a single power toggle a button of its own', async () => {
    const { http } = renderDevice('#/devices/2002');

    await userEvent.click(await screen.findByRole('button', { name: 'Power on or off' }));

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '2002',
      command: 'PowerToggle',
      live: true,
    });
    expect(screen.queryByRole('button', { name: 'Power' })).toBeNull();
  });

  it('has no power action for a device without power commands', async () => {
    renderDevice('#/devices/2005');

    await screen.findByRole('heading', { name: 'Lamp' });
    expect(screen.queryByRole('button', { name: /Power/ })).toBeNull();
  });

  it('shows the state the Hub reports', async () => {
    renderDevice('#/devices/2001');

    const strip = await screen.findByRole('list', { name: 'Device state' });
    expect(
      within(strip)
        .getAllByRole('listitem')
        .map((chip) => chip.textContent?.trim()),
    ).toEqual(['On', 'HDMI 1', 'Vol 35', 'Playing', 'Example App']);
  });

  it('shows how far a cover is open', async () => {
    const tab = devicesTab([
      { id: '3200', name: 'Blind', type: 'HomeAssistant', group: 'cover', commands: [] },
    ]);
    tab.hub.deviceStates = {
      '3200': {
        device: '3200',
        source: 'ha',
        available: true,
        power: 'unknown',
        input: null,
        level: 0.37,
        since: null,
        age: null,
      },
    };
    renderDevice('#/devices/3200', { tab });

    const strip = await screen.findByRole('list', { name: 'Device state' });
    expect(
      within(strip)
        .getAllByRole('listitem')
        .map((chip) => chip.textContent?.trim()),
    ).toEqual(['Open', '37%']);
  });

  it('follows the state the Hub pushes, and shows none without a source', async () => {
    const tab = renderDevice('#/devices/2001');
    await screen.findByRole('list', { name: 'Device state' });

    tab.hub.deviceStates = {};
    await waitFor(() => expect(screen.queryByRole('list', { name: 'Device state' })).toBeNull());

    tab.hub.deviceStates = { '2001': { ...deviceStateOnFixture, available: false } };
    expect(await screen.findByRole('list', { name: 'Device state' })).toHaveTextContent(
      'State unknown',
    );
  });

  it('shows the state as unknown while the Hub is not connected', async () => {
    const tab = renderDevice('#/devices/2001');
    await screen.findByRole('list', { name: 'Device state' });

    tab.hub.connection = 'unreachable';

    const strip = await screen.findByRole('list', { name: 'Device state' });
    await waitFor(() => expect(strip).toHaveTextContent('State unknown'));
    expect(strip).not.toHaveTextContent('HDMI 1');
  });

  it('says so once the device is removed from the Hub', async () => {
    const tab = renderDevice('#/devices/2005');
    await screen.findByRole('heading', { name: 'Lamp' });

    tab.inventoryHttp.get.mockResolvedValueOnce({ devices: [] });
    tab.hub.configRevisions = { devices: 1 };

    expect(await screen.findByText('This device is not on the Hub.')).toBeTruthy();
    expect(screen.getByRole('heading', { name: 'Device' })).toBeTruthy();
  });

  describe('Remote tab', () => {
    const remoteTab = () => devicesTab(remoteDevicesFixture);
    const keypad = () => screen.findByRole('group', { name: 'Keypad' });

    it('sends the keypad’s keys straight to the device, outside any activity', async () => {
      const { http } = renderDevice('#/devices/3001', { tab: remoteTab() });

      const tabs = await screen.findByRole('tablist', { name: 'Device views' });
      expect(within(tabs).getByRole('tab', { name: 'Remote' })).toHaveAttribute(
        'aria-selected',
        'true',
      );
      await userEvent.click(within(await keypad()).getByRole('button', { name: 'Mute' }));

      expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
        deviceId: '3001',
        command: 'Mute',
        live: true,
      });
      expect(screen.getByRole('status')).toHaveTextContent('Mute → AV Receiver · Mute');
      // The keys of the device alone: the TV's channels are not its.
      expect(within(await keypad()).queryByRole('button', { name: 'Channel up' })).toBeNull();
      expect(screen.queryByRole('tab', { name: 'Keyboard' })).toBeNull();
    });

    it('sends a digit of the number pad in More keys to the device', async () => {
      const { http } = renderDevice('#/devices/3003', { tab: remoteTab() });
      await userEvent.click(within(await keypad()).getByRole('button', { name: 'More keys' }));
      const sheet = within(screen.getByRole('dialog', { name: 'More keys' }));

      await userEvent.click(sheet.getByRole('button', { name: '5' }));

      expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
        deviceId: '3003',
        command: 'Number5',
        live: true,
      });
    });

    it('offers a Bluetooth device’s keyboard and touchpad', async () => {
      renderDevice('#/devices/3002', { tab: remoteTab() });

      await userEvent.click(await screen.findByRole('tab', { name: 'Keyboard' }));
      const modes = screen.getByRole('tablist', { name: 'Remote mode' });
      expect(within(modes).getByRole('tab', { name: 'Keyboard' })).toHaveAttribute(
        'aria-selected',
        'true',
      );
      expect(screen.getByText('Target: Streaming Box')).toBeInTheDocument();
      expect(screen.getByRole('group', { name: 'Keyboard' })).toBeInTheDocument();
      expect(screen.getByRole('tab', { name: 'Touchpad' })).toBeInTheDocument();
    });

    it('shows the device’s own saved buttons, and those of the next device', async () => {
      const tab = remoteTab();
      const button = (deviceId: string, command: string, label: string) => ({
        deviceId,
        command,
        label,
      });
      tab.http.get.mockResolvedValue({
        ok: true,
        layouts: {
          // A button of another device is not this device's to send.
          device_3001: {
            grid: [button('3001', 'InputHdmi1', 'HDMI 1'), button('3003', 'Source', 'TV')],
          },
          device_3002: { grid: [button('3002', 'SkipBack', 'Skip back')] },
          activity_3001: { grid: [button('3001', 'Back', 'From the activity')] },
        },
      });
      const { rerender } = renderDevice('#/devices/3001', { tab });
      const expectOnScreen = async (labels: string[]) => {
        const region = within(await keypad()).getByRole('region', { name: 'On-screen buttons' });
        await waitFor(() =>
          expect(
            within(region)
              .getAllByRole('button')
              .map((key) => key.textContent),
          ).toEqual(labels),
        );
      };

      await expectOnScreen(['HDMI 1']);
      expect(tab.http.get).toHaveBeenCalledWith('/api/ui-remote-layout');

      await rerender({ params: { id: '3002' } });
      expect(await screen.findByRole('heading', { name: 'Streaming Box' })).toBeTruthy();
      await expectOnScreen(['Skip back']);
    });

    it('says what Power sent in the keyboard and touchpad modes too', async () => {
      renderDevice('#/devices/2002');
      await userEvent.click(await screen.findByRole('tab', { name: 'Keyboard' }));

      await userEvent.click(screen.getByRole('button', { name: 'Power on or off' }));

      expect(await screen.findByText('Sent PowerToggle to Media Player')).toBeInTheDocument();
    });

    it('splits the keypad as the Control layout setting says, for the device alone', async () => {
      initRemoteLayout().setPreference('split');
      try {
        const { http, rerender } = renderDevice('#/devices/3001', { tab: remoteTab() });
        const pad = within(await keypad());

        await userEvent.click(pad.getByRole('button', { name: 'Mute' }));
        expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
          deviceId: '3001',
          command: 'Mute',
          live: true,
        });
        // Said once (the key under the mouse is previewed too, on screen only).
        const said = screen.getAllByRole('status').map((line) => line.textContent);
        expect(said.filter((text) => text === 'Mute → AV Receiver · Mute')).toHaveLength(1);
        await userEvent.click(pad.getByRole('tab', { name: 'Other keys' }));
        expect(pad.getByRole('tabpanel')).toHaveAccessibleName('Other keys');

        // Another device starts on Navigation again.
        await rerender({ params: { id: '3002' } });
        await screen.findByRole('heading', { name: 'Streaming Box' });
        expect(within(await keypad()).getByRole('tabpanel')).toHaveAccessibleName('Navigation');
      } finally {
        initRemoteLayout().setPreference('standard');
      }
    });

    it('starts another device on its buttons', async () => {
      const { rerender } = renderDevice('#/devices/3002', { tab: remoteTab() });
      await userEvent.click(await screen.findByRole('tab', { name: 'Touchpad' }));

      await rerender({ params: { id: '3001' } });
      await rerender({ params: { id: '3002' } });

      expect(await keypad()).toBeInTheDocument();
    });
  });

  it('says on the Remote tab which power command went out', async () => {
    renderDevice('#/devices/2001');
    await userEvent.click(await screen.findByRole('button', { name: 'Power' }));

    await userEvent.click(screen.getByRole('menuitem', { name: 'Turn off' }));

    expect(await screen.findByRole('status')).toHaveTextContent('Sent PowerOff to TV');
  });

  it('lists the commands on the Commands tab and sends one straight to the device', async () => {
    const { http } = renderDevice('#/devices/2001/commands');

    expect(await screen.findByRole('tab', { name: 'Commands (3)' })).toHaveAttribute(
      'aria-selected',
      'true',
    );
    await userEvent.click(within(await commandList()).getByRole('button', { name: /PowerOn/ }));

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '2001',
      command: 'PowerOn',
      live: true,
    });
    expect(await screen.findByText('Sent PowerOn to TV')).toBeTruthy();
  });

  it('searches the commands and counts what it keeps', async () => {
    renderDevice('#/devices/2001/commands');
    await commandList();
    const search = screen.getByRole('searchbox', { name: 'Search commands' });
    expect(search).toHaveAccessibleDescription('3 commands');

    await userEvent.type(search, 'power');
    expect(search).toHaveAccessibleDescription('2 of 3 commands');
    expect(
      within(await commandList())
        .getAllByRole('button')
        .map((row) => row.textContent?.trim()),
    ).toEqual(['PowerOn', 'PowerOff']);

    await userEvent.type(screen.getByRole('searchbox'), 'x');
    expect(screen.getByText('No command matches "powerx".')).toBeTruthy();
  });

  it('starts the next device afresh when the screen stays for another id', async () => {
    const { rerender } = renderDevice('#/devices/2001/commands');
    await userEvent.type(await screen.findByRole('searchbox', { name: 'Search commands' }), 'on');
    await userEvent.click(within(await commandList()).getByRole('button', { name: /PowerOn/ }));
    await screen.findByText('Sent PowerOn to TV');

    await rerender({ params: { id: '2002' } });

    expect(await screen.findByRole('heading', { name: 'Media Player' })).toBeTruthy();
    expect(screen.getByRole('searchbox', { name: 'Search commands' })).toHaveValue('');
    expect(screen.queryByText('Sent PowerOn to TV')).toBeNull();
  });

  it('keeps the search and the status line across a change of tab', async () => {
    const { rerender } = renderDevice('#/devices/2001/commands');
    await userEvent.type(await screen.findByRole('searchbox', { name: 'Search commands' }), 'on');
    await userEvent.click(within(await commandList()).getByRole('button', { name: /PowerOn/ }));
    await screen.findByText('Sent PowerOn to TV');

    // The shell passes new params on every navigation, a tab change included.
    await rerender({ params: { id: '2001' } });

    expect(screen.getByRole('searchbox', { name: 'Search commands' })).toHaveValue('on');
    expect(screen.getByText('Sent PowerOn to TV')).toBeTruthy();
  });

  it('sends the tapped one of two same-named commands of a combined device', async () => {
    const { http } = renderDevice('#/devices/2004/commands');

    const rows = within(await commandList()).getAllByRole('button');
    expect(rows.map((row) => row.textContent?.replace(/\s+/g, ' ').trim())).toEqual([
      'Play Network',
      'Play IR',
    ]);
    await userEvent.click(rows[1]);

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '2004',
      command: 'Play',
      commandId: 'c_00000002',
      transport: 'ir',
      live: true,
    });
  });

  it('opens a device hidden from the list by its address', async () => {
    renderDevice('#/devices/2003/commands');

    expect(await screen.findByRole('heading', { name: 'Projector' })).toBeTruthy();
    expect(within(await commandList()).getByRole('button', { name: /PowerToggle/ })).toBeTruthy();
  });

  it('says so for a device the Hub does not have', async () => {
    renderDevice('#/devices/9999');

    expect(await screen.findByText('This device is not on the Hub.')).toBeTruthy();
    expect(screen.getByRole('heading', { name: 'Device' })).toBeTruthy();
  });

  it('cannot send while the Hub is out of reach', async () => {
    const tab = devicesTab();
    tab.hub.connection = 'unreachable';
    renderDevice('#/devices/2001/commands', { tab });

    expect(within(await commandList()).getByRole('button', { name: /PowerOn/ })).toBeDisabled();
    await userEvent.click(screen.getByRole('button', { name: 'Power' }));
    expect(screen.getByRole('menuitem', { name: 'Turn on' })).toBeDisabled();
  });

  it("opens the device's settings for an administrator only", async () => {
    renderDevice('#/devices/2001', { role: 'admin' });

    await userEvent.click(await screen.findByRole('button', { name: 'Device settings' }));

    await waitFor(() => expect(window.location.hash).toBe('#/devices/2001/settings'));
  });

  it('names the settings under the tabs on an expanded window, not in the top bar', async () => {
    renderDevice('#/devices/2001', { role: 'admin', size: 'expanded' });

    const link = await screen.findByRole('link', { name: 'Device settings' });
    expect(link).toHaveAttribute('href', '#/devices/2001/settings');
    expect(screen.queryByRole('button', { name: 'Device settings' })).toBeNull();
    // Reading order: the picker, its tabs, then the settings.
    const tabs = screen.getByRole('tablist', { name: 'Device views' });
    const following = Node.DOCUMENT_POSITION_FOLLOWING;
    expect(
      screen.getByRole('combobox', { name: 'Device' }).compareDocumentPosition(tabs) & following,
    ).toBeTruthy();
    expect(tabs.compareDocumentPosition(link) & following).toBeTruthy();
  });

  it.each(['compact', 'expanded'] as const)(
    'shows no settings to the user role (%s)',
    async (size) => {
      renderDevice('#/devices/2001', { size });
      await screen.findByRole('heading', { name: 'TV' });

      expect(screen.queryByRole('button', { name: 'Device settings' })).toBeNull();
      expect(screen.queryByRole('link', { name: 'Device settings' })).toBeNull();
    },
  );

  it('sends every command of the device from Send all, and stops when the sheet closes', async () => {
    const { http } = renderDevice('#/devices/2001/commands');

    await userEvent.click(await screen.findByRole('button', { name: 'Send all' }));
    const sheet = screen.getByRole('dialog', { name: 'Send all: TV' });
    vi.useFakeTimers();
    await fireEvent.click(within(sheet).getByRole('button', { name: 'Send 3 commands' }));
    expect(http.post).toHaveBeenCalledWith(
      '/api/ir-send',
      { deviceId: '2001', command: 'PowerOn' },
      { timeoutMs: 30000 },
    );
    await fireEvent.click(within(sheet).getByRole('button', { name: 'Close' }));

    expect(screen.queryByRole('dialog')).toBeNull();
    await vi.advanceTimersByTimeAsync(DEFAULT_GAP_MS);
    expect(http.post).toHaveBeenCalledTimes(1);
  });

  describe('command editors', () => {
    const livingTv: Device = {
      id: '3001',
      name: 'Living TV',
      type: 'Combined',
      transports: ['ir', 'bt'],
      commands: [
        { id: '1', name: 'PowerOn', transport: 'ir' },
        { id: '2', name: 'Home', transport: 'bt', commandClass: 'repeatable' },
        {
          id: '3',
          name: 'Movie',
          transport: 'macro',
          macroSteps: [
            { type: 'command', command: 'PowerOn', commandId: '1', transport: 'ir' },
            { type: 'delay', delay: 500 },
          ],
        },
      ],
    };
    const tab = () => devicesTab([livingTv]);

    it('names a sequence and an overridden hold behaviour under the command', async () => {
      renderDevice('#/devices/3001/commands', { tab: tab() });

      const rows = within(await commandList()).getAllByRole('button');
      expect(rows.map((row) => row.textContent?.replace(/\s+/g, ' ').trim())).toEqual([
        'PowerOn IR',
        'Home Repeatable (repeat while held) Bluetooth',
        'Movie 2 steps Macro',
      ]);
    });

    it('lets an administrator edit a command, and edit or add a sequence', async () => {
      renderDevice('#/devices/3001/commands', { role: 'admin', tab: tab() });

      await userEvent.click(await screen.findByRole('button', { name: 'Edit Home' }));
      const editor = screen.getByRole('dialog', { name: 'Edit Home' });
      expect(within(editor).getByLabelText('Command name')).toHaveValue('Home');
      await userEvent.click(within(editor).getByRole('button', { name: 'Close' }));

      await userEvent.click(screen.getByRole('button', { name: 'Edit Movie' }));
      expect(screen.getByRole('dialog', { name: 'Edit sequence' })).toBeTruthy();
      expect(screen.getByLabelText('Command name')).toHaveValue('Movie');
      await userEvent.click(screen.getByRole('button', { name: 'Close' }));

      await userEvent.click(screen.getByRole('button', { name: 'New sequence' }));
      expect(screen.getByRole('dialog', { name: 'New sequence' })).toBeTruthy();
      expect(screen.getByLabelText('Command name')).toHaveValue('');
    });

    it('keeps the command name being typed, and its focus, while the Hub’s list is read again (UI_INVENTORY 19.04)', async () => {
      const { hub, inventoryHttp } = renderDevice('#/devices/3001/commands', {
        role: 'admin',
        tab: tab(),
      });
      await userEvent.click(await screen.findByRole('button', { name: 'Edit Home' }));
      const name = within(screen.getByRole('dialog', { name: 'Edit Home' })).getByLabelText(
        'Command name',
      );
      await userEvent.clear(name);
      await userEvent.type(name, 'Menu');

      hub.changeDevices();
      await waitFor(() => expect(inventoryHttp.get).toHaveBeenCalledTimes(2));
      await tick();

      expect(name).toBeInTheDocument();
      expect(name).toHaveValue('Menu');
      expect(name).toHaveFocus();
    });

    it('marks the commands of the Bluetooth link as locked', async () => {
      renderDevice('#/devices/3002/commands', {
        role: 'admin',
        tab: devicesTab([
          {
            id: '3002',
            name: 'Stick',
            type: 'BT',
            commands: [
              { name: 'Home', raw: 'HID:0C:0223' },
              { name: 'Connect', raw: 'HID:00:0000' },
            ],
          },
        ]),
      });

      const rows = within(await commandList()).getAllByRole('button', { name: /^(Home|Connect)/ });
      expect(rows.map((row) => row.textContent?.replace(/\s+/g, ' ').trim())).toEqual([
        'Home',
        'Connect Locked',
      ]);
    });

    it('offers no editor for the commands of a Home Assistant device', async () => {
      renderDevice('#/devices/2005/commands', { role: 'admin' });
      await commandList();

      expect(screen.queryByRole('button', { name: /^Edit / })).toBeNull();
      expect(screen.queryByRole('button', { name: 'New sequence' })).toBeNull();
    });

    it('shows the commands of the transport picked, and all again without a pick', async () => {
      renderDevice('#/devices/3001/commands', { tab: tab() });
      await commandList();
      const search = screen.getByRole('searchbox', { name: 'Search commands' });
      const transports = screen.getByRole('group', { name: 'Transport' });

      await userEvent.click(within(transports).getByRole('button', { name: 'Bluetooth' }));
      expect(within(await commandList()).getAllByRole('button')).toHaveLength(1);
      expect(search).toHaveAccessibleDescription('1 of 3 commands');

      await userEvent.click(within(transports).getByRole('button', { name: 'IR' }));
      expect(within(transports).getByRole('button', { name: 'Bluetooth' })).toHaveAttribute(
        'aria-pressed',
        'false',
      );
      await userEvent.click(within(transports).getByRole('button', { name: 'IR' }));
      expect(within(await commandList()).getAllByRole('button')).toHaveLength(3);
    });

    it('lets a pick go once a reload drops its transport', async () => {
      const shown = renderDevice('#/devices/3001/commands', { tab: tab() });
      await commandList();
      const transports = screen.getByRole('group', { name: 'Transport' });
      await userEvent.click(within(transports).getByRole('button', { name: 'Bluetooth' }));
      expect(within(await commandList()).getAllByRole('button')).toHaveLength(1);

      shown.inventoryHttp.get.mockResolvedValueOnce({
        devices: [{ ...livingTv, transports: ['ir'] }],
      });
      shown.hub.configRevisions = { devices: 1 };

      await waitFor(() => expect(screen.queryByRole('group', { name: 'Transport' })).toBeNull());
      expect(within(await commandList()).getAllByRole('button')).toHaveLength(3);

      // The transport coming back with a later reload does not bring the pick back with it.
      shown.inventoryHttp.get.mockResolvedValueOnce({ devices: [livingTv] });
      shown.hub.configRevisions = { devices: 2 };

      const back = await screen.findByRole('group', { name: 'Transport' });
      expect(within(back).getByRole('button', { name: 'Bluetooth' })).toHaveAttribute(
        'aria-pressed',
        'false',
      );
      expect(within(await commandList()).getAllByRole('button')).toHaveLength(3);
    });

    it('drops the pick when the screen stays for another combined device', async () => {
      const { rerender } = renderDevice('#/devices/3001/commands', {
        tab: devicesTab([livingTv, { ...livingTv, id: '3004', name: 'Bedroom TV' }]),
      });
      await commandList();
      const transports = screen.getByRole('group', { name: 'Transport' });
      await userEvent.click(within(transports).getByRole('button', { name: 'Bluetooth' }));
      expect(within(await commandList()).getAllByRole('button')).toHaveLength(1);

      await rerender({ params: { id: '3004' } });

      expect(await screen.findByRole('heading', { name: 'Bedroom TV' })).toBeTruthy();
      const next = screen.getByRole('group', { name: 'Transport' });
      for (const chip of within(next).getAllByRole('button')) {
        expect(chip).toHaveAttribute('aria-pressed', 'false');
      }
      expect(within(await commandList()).getAllByRole('button')).toHaveLength(3);
    });

    it('lights the IR badge of a plugin command while its alternative is on', async () => {
      renderDevice('#/devices/3003/commands', {
        tab: devicesTab([
          {
            id: '3003',
            name: 'Smart TV',
            type: 'plugin:lgtv',
            plugin: 'lgtv',
            config: { useIr: 'true' },
            commands: [
              {
                name: 'HDMI 1',
                keyCode: 'PLUGIN:lgtv:hdmi1',
                irKeyCode: 'G:NEC1:(1)()():3',
                irWhen: 'useIr',
              },
              { name: 'Home', keyCode: 'PLUGIN:lgtv:home' },
            ],
          },
        ]),
      });

      const rows = within(await commandList()).getAllByRole('button');
      expect(rows.map((row) => row.textContent?.replace(/\s+/g, ' ').trim())).toEqual([
        'HDMI 1 Sent as infrared: useIr is on IR',
        'Home',
      ]);
      expect(within(rows[0]).getByText('IR')).toHaveClass('active');
    });

    it('opens the command creators on the transport picked, else the first one', async () => {
      renderDevice('#/devices/3001/commands', { role: 'admin', tab: tab() });
      await commandList();
      const add = screen.getByRole('link', { name: 'Add command' });
      expect(add).toHaveAttribute('href', '#/devices/3001/commands/add/ir');

      const transports = screen.getByRole('group', { name: 'Transport' });
      await userEvent.click(within(transports).getByRole('button', { name: 'Bluetooth' }));
      expect(add).toHaveAttribute('href', '#/devices/3001/commands/add/bt');
    });

    it('offers Add command on a device without commands, to administrators only', async () => {
      const empty: Device = { id: '3002', name: 'Box', type: 'BT', commands: [] };
      renderDevice('#/devices/3002/commands', { role: 'admin', tab: devicesTab([empty]) });
      expect(await screen.findByRole('link', { name: 'Add command' })).toHaveAttribute(
        'href',
        '#/devices/3002/commands/add/bt',
      );
    });

    it('leads from the Remote tab of a device without commands to adding one', async () => {
      const tv: Device = { id: '3010', name: 'TV', type: 'IR', commands: [] };
      renderDevice('#/devices/3010', { role: 'admin', tab: devicesTab([tv]) });

      expect(await screen.findByText('This device has no commands yet.')).toBeVisible();
      expect(screen.getByRole('link', { name: 'Add command' })).toHaveAttribute(
        'href',
        '#/devices/3010/commands/add/ir',
      );
      expect(screen.queryByRole('button', { name: 'More keys' })).toBeNull();
    });

    it('keeps the keyboard of a Bluetooth device without commands on its Remote tab', async () => {
      const box: Device = { id: '3011', name: 'Box', type: 'BT', commands: [] };
      renderDevice('#/devices/3011', { tab: devicesTab([box]) });

      expect(await screen.findByText('This device has no commands yet.')).toBeVisible();
      expect(screen.queryByRole('link', { name: 'Add command' })).toBeNull();
      expect(screen.getByRole('tab', { name: 'Keyboard' })).toBeVisible();
    });

    it('leaves the IR badge unlit while the setting reads as off', async () => {
      renderDevice('#/devices/3003/commands', {
        tab: devicesTab([
          {
            id: '3003',
            name: 'Smart TV',
            type: 'plugin:lgtv',
            plugin: 'lgtv',
            config: { useIr: 'false' },
            commands: [
              {
                name: 'HDMI 1',
                keyCode: 'PLUGIN:lgtv:hdmi1',
                irKeyCode: 'G:NEC1:(1)()():3',
                irWhen: 'useIr',
              },
            ],
          },
        ]),
      });

      const [row] = within(await commandList()).getAllByRole('button');
      expect(row.textContent?.replace(/\s+/g, ' ').trim()).toBe(
        'HDMI 1 Infrared once useIr is on IR',
      );
      expect(within(row).getByText('IR')).not.toHaveClass('active');
    });

    it('offers no editor to the user role', async () => {
      renderDevice('#/devices/3001/commands', { tab: tab() });
      await commandList();
      expect(screen.queryByRole('link', { name: 'Add command' })).toBeNull();

      expect(screen.queryByRole('button', { name: /^Edit / })).toBeNull();
      expect(screen.queryByRole('button', { name: 'New sequence' })).toBeNull();
    });
  });
});
