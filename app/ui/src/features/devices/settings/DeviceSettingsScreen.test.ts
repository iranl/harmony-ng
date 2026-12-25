import magicWand from '@phosphor-icons/core/assets/regular/magic-wand.svg?raw';
import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { phosphorPaths } from '../../../lib/icons/phosphor';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import { HubError } from '../../../lib/services/http';
import type { ActivityStep, BtStatusEvent, Device, HubSnapshot } from '../../../lib/services/types';
import { btStatusFixture } from '../../../test/fixtures/btStatus';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import { pluginsFixture } from '../../../test/fixtures/plugins';
import { snapshotWith } from '../../../test/fixtures/snapshot';
import { devicesTab } from '../../../test/harness/devices-tab.svelte';
import { holdNextCall, mockHubHttp } from '../../../test/mock-hub-http';
import DeviceSettingsScreen from './DeviceSettingsScreen.svelte';

const plugged: Device = {
  id: '2006',
  name: 'Streamer',
  type: 'plugin:demotv',
  plugin: 'demo-tv',
  config: { host: '192.0.2.20', token: 'paired' },
  commands: [{ name: 'Home', keyCode: 'PLUGIN:demo-tv:Home' }],
};

/** Steps as `sanitize_activity_steps()` stores them: `command` before `deviceId`, "0" for none. */
const storedSteps = (steps: ActivityStep[]) =>
  steps.map(({ type, command, deviceId, ...rest }) => ({
    type,
    command,
    ...rest,
    deviceId: deviceId || '0',
  }));

/**
 * The page of one device on a Hub that stores what a device save sends (docs/API.md 3.2) and
 * answers the other calls as `post` says.
 */
function setup(
  id: string,
  post: (path: string, body: never) => Promise<unknown> = async () => ({ ok: true }),
  edit: (device: Device) => Device = (device) => device,
  extra: Device[] = [],
  snapshot: HubSnapshot | null = null,
) {
  const devices: Device[] = [...inventoryFixture.devices, plugged, ...extra].map((device) =>
    device.id === id ? edit({ ...device }) : { ...device },
  );
  const tab = devicesTab(devices);
  const http = mockHubHttp(
    async (path: string): Promise<unknown> => {
      if (path === '/api/bt-status') return btStatusFixture;
      if (path === '/api/plugins') return pluginsFixture;
      throw new HubError('http', 'not here', { status: 404 });
    },
    async (path: string, body: { deviceId: string }): Promise<unknown> => {
      if (path !== '/api/device-save') return post(path, body as never);
      const { deviceId, ...changes } = body as Partial<Device> & { deviceId: string };
      const index = devices.findIndex((device) => device.id === deviceId);
      devices[index] = { ...devices[index], ...changes };
      for (const field of ['powerOnSequence', 'powerOffSequence'] as const) {
        const steps = changes[field];
        if (Array.isArray(steps)) devices[index][field] = storedSteps(steps);
      }
      return { ok: true, deviceId };
    },
  );
  const router = createRouter();
  const snackbar = { show: vi.fn(() => 1) };
  const hub = { btStatus: null as BtStatusEvent | null, snapshot };
  render(DeviceSettingsScreen, {
    props: { params: { id }, inventory: tab.inventory, hub, http, snackbar },
    context: routerContext(router),
  });
  return { ...tab, http, router, snackbar, devices };
}

const save = () => screen.getByRole('button', { name: 'Save' });

async function setNumber(name: string, value: number): Promise<void> {
  const input = screen.getByRole('spinbutton', { name });
  await userEvent.clear(input);
  await userEvent.type(input, String(value));
  await userEvent.tab();
}

afterEach(() => {
  vi.restoreAllMocks();
});

describe('DeviceSettingsScreen', () => {
  it('waits for the save before leaving, without asking', async () => {
    const { http, router } = setup('2001');
    await userEvent.type(await screen.findByRole('textbox', { name: 'Name' }), ' 2');
    const answer = holdNextCall(http.post);
    await userEvent.click(save());
    await router.navigate('/devices');
    expect(router.leavePending).toBe(false);
    expect(router.path).toBe('/');

    answer();
    await waitFor(() => expect(router.path).toBe('/devices'));
  });

  it('saves only what changed, then shows what the Hub stored', async () => {
    const { http, inventoryHttp, snackbar } = setup('2001');
    const name = await screen.findByRole('textbox', { name: 'Name' });
    expect(save()).toBeDisabled();

    await userEvent.clear(name);
    await userEvent.type(name, 'Living TV ');
    await userEvent.clear(screen.getByRole('textbox', { name: 'Manufacturer' }));
    await userEvent.type(screen.getByRole('textbox', { name: 'Manufacturer' }), 'Acme');
    await userEvent.type(screen.getByRole('textbox', { name: 'Model' }), 'b ');
    await setNumber('Between commands (ms)', 150);
    await userEvent.click(screen.getByRole('switch', { name: /Hide on the remote/ }));
    await userEvent.click(screen.getByRole('switch', { name: /Hide in Devices/ }));
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith('/api/device-save', {
      deviceId: '2001',
      name: 'Living TV',
      manufacturer: 'Acme',
      model: 'Panel-1b',
      interKeyDelay: 150,
      hideOnRemote: true,
      hideInDevicesTab: true,
    });
    await waitFor(() => expect(inventoryHttp.get).toHaveBeenCalledTimes(2));
    expect(snackbar.show).toHaveBeenCalledWith('Device settings saved.');
    expect(screen.getByRole('textbox', { name: 'Name' })).toHaveValue('Living TV');
    expect(save()).toBeDisabled();
  });

  it('keeps what was saved when the list cannot be read again', async () => {
    const { inventory, inventoryHttp } = setup('2001');
    const name = await screen.findByRole('textbox', { name: 'Name' });
    await userEvent.clear(name);
    await userEvent.type(name, 'Living TV');
    inventoryHttp.get.mockRejectedValueOnce(new HubError('network', 'offline'));

    await userEvent.click(save());

    await waitFor(() => expect(inventoryHttp.get).toHaveBeenCalledTimes(2));
    expect(screen.getByRole('textbox', { name: 'Name' })).toHaveValue('Living TV');
    expect(save()).toBeDisabled();
    // The next read finds the saved device: nothing changed elsewhere.
    await inventory.load();
    expect(screen.queryByRole('button', { name: 'Reload' })).toBeNull();
    expect(screen.getByRole('textbox', { name: 'Name' })).toHaveValue('Living TV');
  });

  it('sends the timings, warm-up and blasters, each held to its limit', async () => {
    const { http } = setup('2001');
    await screen.findByRole('textbox', { name: 'Name' });

    // Delays go up to 10 s, repeats up to 20, the warm-up up to 120 s (docs/API.md 3.2); the app
    // also rounds the delays to 10 ms.
    await setNumber('After another device (ms)', 99999);
    await setNumber('Between repeats (ms)', 1234);
    await setNumber('Frames after the first', 50);
    await setNumber('Warm-up time (ms)', 500000);
    await userEvent.click(screen.getByRole('switch', { name: /Keep powered on/ }));
    await userEvent.selectOptions(
      screen.getByRole('combobox', { name: 'IR blasters' }),
      'Hub only',
    );
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith('/api/device-save', {
      deviceId: '2001',
      interDeviceDelay: 10000,
      holdInterKeyDelay: 1230,
      pressMinRepeats: 20,
      powerOnDelay: 120000,
      isPowerAlwaysOn: true,
      controlPort: 1,
    });
  });

  it('sends one save on a double click, and keeps a list read meanwhile from the form', async () => {
    const { http, inventory, devices } = setup('2001');
    const name = await screen.findByRole('textbox', { name: 'Name' });
    await userEvent.clear(name);
    await userEvent.type(name, 'Living TV');
    const store = http.post.getMockImplementation()!;
    let answer: () => void = () => undefined;
    http.post.mockImplementationOnce(
      (...args) => new Promise((resolve) => (answer = () => resolve(store(...args)))),
    );

    await userEvent.dblClick(save());
    expect(name).toBeDisabled();
    // Another client changes the device while the Hub is still saving this one.
    devices[0] = { ...devices[0], model: 'Panel-2' };
    await inventory.load();
    expect(name).toHaveValue('Living TV');
    expect(screen.queryByRole('button', { name: 'Reload' })).toBeNull();
    answer();

    await waitFor(() =>
      expect(screen.getByRole('textbox', { name: 'Model' })).toHaveValue('Panel-2'),
    );
    expect(screen.getByRole('textbox', { name: 'Name' })).toHaveValue('Living TV');
    expect(http.post.mock.calls.filter(([path]) => path === '/api/device-save')).toHaveLength(1);
    expect(save()).toBeDisabled();
  });

  it('shows the first problem and keeps the form from being saved', async () => {
    setup('2001');
    await userEvent.clear(await screen.findByRole('textbox', { name: 'Name' }));

    expect(screen.getByText('Give the device a name.')).toBeTruthy();
    expect(save()).toBeDisabled();
  });

  it("keeps the input after a refused save and shows the Hub's message", async () => {
    const { http, snackbar } = setup('2001');
    await screen.findByRole('textbox', { name: 'Name' });
    await setNumber('Between commands (ms)', 150);
    http.post.mockRejectedValueOnce(new HubError('http', 'devices.json is full', { status: 413 }));

    await userEvent.click(save());

    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith(
        'The settings could not be saved: devices.json is full',
        expect.anything(),
      ),
    );
    expect(screen.getByRole('spinbutton', { name: 'Between commands (ms)' })).toHaveValue(150);
    expect(save()).toBeEnabled();
  });

  it('asks before leaving with unsaved changes, and holds a push to the remotes meanwhile', async () => {
    const { router } = setup('2001');
    const alwaysOn = await screen.findByRole('switch', { name: /Keep powered on/ });
    expect(router.pushHeld).toBe(false);
    await userEvent.click(alwaysOn);
    expect(router.pushHeld).toBe(true);

    await router.navigate('/devices/2001');

    expect(router.leavePending).toBe(true);
  });

  it('holds a push to the remotes until the Hub has saved the changes', async () => {
    const { http, router } = setup('2001');
    await userEvent.click(await screen.findByRole('switch', { name: /Keep powered on/ }));
    const store = http.post.getMockImplementation()!;
    let answer: () => void = () => undefined;
    http.post.mockImplementationOnce(
      (...args) => new Promise((resolve) => (answer = () => resolve(store(...args)))),
    );

    await userEvent.click(save());
    expect(router.pushHeld).toBe(true);
    answer();

    await waitFor(() => expect(router.pushHeld).toBe(false));
  });

  it('stores the power steps of the mode chosen, and the custom steps edited', async () => {
    const { http } = setup('2001');
    await userEvent.click(await screen.findByRole('radio', { name: /Discrete/ }));
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith('/api/device-save', {
      deviceId: '2001',
      powerOnSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOn' }],
      powerOffSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOff' }],
    });
    // The stored steps read back as the mode they are, with nothing left to save.
    await waitFor(() => expect(screen.getByRole('radio', { name: /Discrete/ })).toBeChecked());
    expect(screen.getByRole('radio', { name: /Toggle/ })).toBeDisabled();
    expect(save()).toBeDisabled();

    await userEvent.click(screen.getByRole('radio', { name: /Custom steps/ }));
    const steps = screen.getByRole('list', { name: 'Turn on' });
    expect(within(steps).getAllByRole('listitem')).toHaveLength(1);
    expect(screen.queryByRole('button', { name: /Switched/ })).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    await userEvent.click(save());

    expect(http.post).toHaveBeenLastCalledWith('/api/device-save', {
      deviceId: '2001',
      powerOnSequence: [
        { type: 'Command', deviceId: '2001', command: 'PowerOn' },
        { type: 'Delay', deviceId: '0', command: '', delay: 1000 },
      ],
      powerOffSequence: [{ type: 'Command', deviceId: '2001', command: 'PowerOff' }],
    });
  });

  it('sets the value of a Combined device’s Home Assistant power step', async () => {
    // The step's command points at a select of another device (docs/API.md 3.10, 12.4).
    const lounge: Device = {
      id: '2007',
      name: 'Lounge',
      type: 'HomeAssistant',
      commands: [
        { name: 'Input', kind: 'select', options: ['TV', 'HDMI 2'], ha: { key: 'input' } },
      ],
    };
    const step = { type: 'Command', deviceId: '2008', command: 'Input', commandId: 'c_ha' };
    const room: Device = {
      id: '2008',
      name: 'Room',
      type: 'Combined',
      transports: ['ir', 'ha'],
      commands: [
        { id: 'c_ir', name: 'PowerToggle', transport: 'ir', keyCode: '0000 006D ...' },
        { id: 'c_ha', name: 'Input', transport: 'ha', ha: { device: '2007', key: 'input' } },
      ],
      powerOnSequence: [{ ...step, value: 'TV' }],
      powerOffSequence: [],
    };
    const { http } = setup('2008', undefined, undefined, [lounge, room]);

    expect(await screen.findByRole('radio', { name: /Custom steps/ })).toBeChecked();
    const steps = screen.getByRole('list', { name: 'Turn on' });
    const field = within(steps).getByRole('combobox', { name: 'Value' });
    expect(field).toHaveValue('TV');
    await userEvent.selectOptions(field, 'HDMI 2');
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith(
      '/api/device-save',
      expect.objectContaining({ powerOnSequence: [{ ...step, value: 'HDMI 2' }] }),
    );
  });

  it('sends a key again as soon as the steps edited wake the device with it', async () => {
    const home = { type: 'Command', deviceId: '2002', command: 'KEY_ENTER' };
    const { http } = setup(
      '2002',
      undefined,
      (device) => ({ ...device, powerOnSequence: [], powerOffSequence: [] }),
      [],
      snapshotWith('fsm'),
    );
    await userEvent.click(await screen.findByRole('radio', { name: /Custom steps/ }));
    await userEvent.click(screen.getByRole('button', { name: 'Add a command' }));
    const steps = within(screen.getByRole('list', { name: 'Turn on' }));
    await userEvent.selectOptions(steps.getByRole('combobox', { name: 'Command' }), 'KEY_ENTER');
    await userEvent.click(steps.getByText('When it is done, and if it fails'));
    await userEvent.selectOptions(
      steps.getByRole('combobox', { name: 'The step is done' }),
      'acked',
    );
    await userEvent.selectOptions(steps.getByRole('combobox', { name: 'If it fails' }), 'retry');
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith(
      '/api/device-save',
      expect.objectContaining({
        powerOnSequence: [{ ...home, complete: 'acked', on_fail: 'retry' }],
      }),
    );
  });

  it('offers to send a power toggle again by the state source as it is edited', async () => {
    const toggle = [
      { type: 'Command', deviceId: '2002', command: 'PowerToggle' },
      { type: 'Delay' },
    ];
    setup(
      '2002',
      undefined,
      (device) => ({ ...device, powerOnSequence: toggle, powerOffSequence: toggle }),
      [],
      snapshotWith('fsm'),
    );
    await userEvent.click(await screen.findByRole('radio', { name: /Custom steps/ }));
    const again = () => screen.queryByRole('option', { name: 'Send it once more', hidden: true });
    expect(again()).toBeNull();
    await userEvent.click(screen.getByRole('radio', { name: /^Its Bluetooth link/ }));
    expect(again()).not.toBeNull();
  });

  it('waits for the state and the inputs as they are edited', async () => {
    const off = [{ type: 'Command', deviceId: '2001', command: 'Input HDMI 1' }, { type: 'Delay' }];
    const { http } = setup(
      '2001',
      undefined,
      (device) => ({
        ...device,
        powerOffSequence: off,
        inputs: [{ name: 'Old', command: 'PowerOn' }],
      }),
      [],
      snapshotWith('fsm'),
    );
    await userEvent.click(await screen.findByRole('radio', { name: /Custom steps/ }));
    await userEvent.click(screen.getByRole('tab', { name: 'Turn off' }));
    await userEvent.click(screen.getByText('When it is done, and if it fails'));
    expect(screen.queryByRole('combobox', { name: 'The step is done' })).toBeNull();

    await userEvent.click(screen.getByRole('radio', { name: 'Home Assistant reports it' }));
    const name = screen.getByRole('textbox', { name: /^Input name/ });
    await userEvent.clear(name);
    // The save trims the name, so the step has to wait for the trimmed one.
    await userEvent.type(name, 'New ');
    await userEvent.selectOptions(
      screen.getByRole('combobox', { name: 'The step is done' }),
      'verified',
    );
    const shows = screen.getByRole('combobox', { name: 'Its state shows' });
    expect(shows).toHaveValue('off');
    await userEvent.selectOptions(shows, 'Input New');
    await userEvent.click(save());
    expect(http.post).toHaveBeenCalledWith(
      '/api/device-save',
      expect.objectContaining({
        stateSource: 'ha',
        inputs: [{ name: 'New', command: 'PowerOn' }],
        powerOffSequence: [
          { ...off[0], complete: 'verified', verify: { condition: 'input=New' } },
          off[1],
        ],
      }),
    );
  });

  it('shows power steps stored without a device as steps of the device', async () => {
    setup('2001', undefined, (device) => ({
      ...device,
      powerOnSequence: [{ type: 'Command', command: 'PowerOn', deviceId: '0', hold: 500 }],
      powerOffSequence: [{ type: 'Command', command: 'PowerOff', deviceId: '0' }],
    }));

    expect(await screen.findByRole('radio', { name: /Custom steps/ })).toBeChecked();
    const steps = screen.getByRole('list', { name: 'Turn on' });
    expect(within(steps).getByRole('combobox', { name: 'Device' })).toHaveDisplayValue('TV');
    expect(save()).toBeDisabled();
  });

  it('says when a setting edited here changed on the Hub meanwhile, and reloads it', async () => {
    const { inventory, devices } = setup('2001');
    await screen.findByRole('textbox', { name: 'Name' });
    await setNumber('Between commands (ms)', 150);

    // A change this form does not edit is taken in silently: a toggle learnt meanwhile.
    expect(screen.getByRole('radio', { name: /Toggle/ })).toBeDisabled();
    devices[0] = { ...devices[0], commands: [...devices[0].commands, { name: 'PowerToggle' }] };
    await inventory.load();
    await waitFor(() => expect(screen.getByRole('radio', { name: /Toggle/ })).toBeEnabled());
    expect(screen.queryByRole('button', { name: 'Reload' })).toBeNull();

    devices[0] = { ...devices[0], name: 'Kitchen TV' };
    await inventory.load();
    await userEvent.click(await screen.findByRole('button', { name: 'Reload' }));

    expect(screen.getByRole('textbox', { name: 'Name' })).toHaveValue('Kitchen TV');
    expect(screen.getByRole('spinbutton', { name: 'Between commands (ms)' })).toHaveValue(100);
    expect(save()).toBeDisabled();
  });

  it('keeps the name being typed, and its focus, while the Hub’s list is read again (UI_INVENTORY 19.04)', async () => {
    const { inventory, devices } = setup('2001');
    const name = await screen.findByRole('textbox', { name: 'Name' });
    await userEvent.clear(name);
    await userEvent.type(name, 'Den TV');

    devices[0] = { ...devices[0], commands: [...devices[0].commands, { name: 'PowerToggle' }] };
    await inventory.load();
    await inventory.load();

    expect(name).toHaveValue('Den TV');
    expect(name).toHaveFocus();
  });

  it('converts a device to a combined device after asking, keeping its commands', async () => {
    const { http } = setup('2001');
    await userEvent.click(
      await screen.findByRole('button', { name: 'Convert to combined device' }),
    );
    const dialog = screen.getByRole('alertdialog', { name: 'Convert TV to a combined device?' });

    await userEvent.click(
      within(dialog).getByRole('button', { name: 'Convert to combined device' }),
    );

    expect(http.post).toHaveBeenCalledWith('/api/device-save', {
      deviceId: '2001',
      type: 'Combined',
    });
    expect(await screen.findByRole('switch', { name: 'IR' })).toBeTruthy();
  });

  it('changes the transports of a combined device in its own order', async () => {
    const { http } = setup('2004');
    await userEvent.click(await screen.findByRole('switch', { name: 'MQTT' }));
    await userEvent.click(screen.getByRole('switch', { name: 'TCP' }));
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith('/api/device-save', {
      deviceId: '2004',
      transports: ['ir', 'mqtt'],
    });
  });

  it('adds the plugin transport to a combined device once a plugin is picked', async () => {
    const { http } = setup('2004');
    await userEvent.click(await screen.findByRole('switch', { name: 'Plugin' }));

    expect(screen.getByText('Pick the plugin of the plugin transport.')).toBeTruthy();
    expect(save()).toBeDisabled();
    await userEvent.click(await screen.findByRole('switch', { name: 'Demo TV' }));
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith('/api/device-save', {
      deviceId: '2004',
      transports: ['tcp', 'ir', 'plugin'],
      plugin: 'demo-tv',
      plugins: { 'demo-tv': {} },
    });
  });

  it("edits a plugin device's settings with the plugin's fields, keeping the others", async () => {
    const { http } = setup('2006');
    const host = await screen.findByRole('textbox', { name: 'Hostname / IP Address' });
    expect(host).toHaveValue('192.0.2.20');
    await userEvent.clear(host);
    // Typed key by key: the space survives though the stored value is trimmed.
    await userEvent.type(host, 'living room tv');
    expect(host).toHaveValue('living room tv');
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith('/api/device-save', {
      deviceId: '2006',
      config: { host: 'living room tv', token: 'paired' },
    });
  });

  it('offers Home Assistant as the state source of any device', async () => {
    setup('2001', undefined, (device) => ({ ...device, stateSource: 'ha' }));

    const source = await screen.findByRole('radio', { name: 'Home Assistant reports it' });
    expect(source).toBeChecked();
    expect(source).toBeEnabled();
    expect(save()).toBeDisabled();
  });

  it('keeps the catalog of a Home Assistant device as it is', async () => {
    setup('2005');

    expect(await screen.findByText('Its name and commands come from Home Assistant.')).toBeTruthy();
    expect(screen.queryByRole('textbox', { name: 'Name' })).toBeNull();
    expect(screen.queryByRole('button', { name: 'Convert to combined device' })).toBeNull();
    expect(screen.queryByRole('spinbutton', { name: 'Between repeats (ms)' })).toBeNull();
  });

  it('draws a Home Assistant device without an icon from its group', async () => {
    setup('2005', undefined, (device) => ({
      ...device,
      icon: undefined,
      name: 'Scenes Living room',
      group: 'scene',
    }));

    const row = await screen.findByRole('button', { name: /^Icon/ });
    expect(row.querySelector('svg path')?.getAttribute('d')).toBe(phosphorPaths(magicWand)[0]);
  });

  describe('inputs', () => {
    const inputs = () => screen.getByRole('region', { name: 'Inputs' });
    const row = (n: number) => within(inputs()).getByRole('group', { name: `Input ${n}` });

    it('adds an input with the command that selects it, and saves the whole list', async () => {
      const { http, devices } = setup('2001');
      expect(await screen.findByText('No inputs yet.')).toBeVisible();

      await userEvent.click(within(inputs()).getByRole('button', { name: 'Add input' }));
      await userEvent.type(within(row(1)).getByRole('textbox', { name: 'Input name' }), ' HDMI 1 ');
      await userEvent.selectOptions(
        within(row(1)).getByRole('combobox', { name: 'Command' }),
        'Input HDMI 1',
      );
      // An empty row is left out of the save.
      await userEvent.click(within(inputs()).getByRole('button', { name: 'Add input' }));
      await userEvent.click(save());

      expect(http.post).toHaveBeenCalledWith('/api/device-save', {
        deviceId: '2001',
        inputs: [{ name: 'HDMI 1', command: 'Input HDMI 1' }],
      });
      await waitFor(() =>
        expect(devices[0].inputs).toEqual([{ name: 'HDMI 1', command: 'Input HDMI 1' }]),
      );
    });

    it('says what is wrong with a row, and keeps the list from being saved', async () => {
      setup('2001', undefined, (device) => ({
        ...device,
        inputs: [{ name: 'HDMI 1', command: 'Input HDMI 1' }],
      }));
      await screen.findByRole('group', { name: 'Input 1' });
      await userEvent.click(within(inputs()).getByRole('button', { name: 'Add input' }));
      await userEvent.type(within(row(2)).getByRole('textbox', { name: 'Input name' }), 'hdmi 1');

      expect(
        within(row(2)).getByRole('textbox', { name: 'Input name' }),
      ).toHaveAccessibleDescription('Another input has this name.');
      expect(within(row(2)).getByRole('combobox', { name: 'Command' })).toHaveAccessibleDescription(
        'Choose the command that selects this input.',
      );
      expect(screen.getByText('Correct the inputs first.')).toBeVisible();
      expect(save()).toBeDisabled();

      // Removing the row leaves the stored list: nothing to save.
      await userEvent.click(within(row(2)).getByRole('button', { name: 'Remove input 2' }));
      expect(save()).toBeDisabled();
      expect(screen.queryByText('Correct the inputs first.')).toBeNull();
    });

    it('shows the Hub’s refusal on the input it names, until the row changes', async () => {
      const { http } = setup('2001');
      await screen.findByRole('region', { name: 'Inputs' });
      await userEvent.click(within(inputs()).getByRole('button', { name: 'Add input' }));
      await userEvent.type(within(row(1)).getByRole('textbox', { name: 'Input name' }), 'TV');
      await userEvent.selectOptions(
        within(row(1)).getByRole('combobox', { name: 'Command' }),
        'PowerOn',
      );
      const refusal = 'inputs[0] "TV": command "PowerOn" is not a command of the device';
      http.post.mockRejectedValueOnce(new HubError('http', refusal, { status: 400 }));
      await userEvent.click(save());

      const name = within(row(1)).getByRole('textbox', { name: 'Input name' });
      await waitFor(() => expect(name).toHaveAccessibleDescription(refusal));
      await userEvent.type(name, ' 2');
      expect(name).not.toHaveAccessibleDescription(refusal);
    });

    it('shows a Home Assistant device’s inputs as Home Assistant gives them', async () => {
      setup('2005', undefined, (device) => ({
        ...device,
        inputs: [{ name: 'TV', command: 'Source' }],
      }));
      expect(
        await screen.findByText(
          'Home Assistant gives this device’s inputs: the options of its input select.',
        ),
      ).toBeVisible();
      expect(within(inputs()).getByText('TV')).toBeVisible();
      expect(within(inputs()).queryByRole('button', { name: 'Add input' })).toBeNull();
      expect(within(inputs()).queryByRole('textbox')).toBeNull();
    });
  });

  it('deletes the device after asking, and goes back to the list', async () => {
    const { http, router, inventoryHttp } = setup('2001');
    const navigate = vi.spyOn(router, 'navigate');
    // Edits are lost with the device: leaving asks nothing.
    await userEvent.click(await screen.findByRole('switch', { name: /Keep powered on/ }));
    await userEvent.click(screen.getByRole('button', { name: 'Delete device' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Delete TV?' });
    expect(dialog).toHaveTextContent('Its 3 commands are deleted with it.');

    await userEvent.click(within(dialog).getByRole('button', { name: 'Delete' }));

    expect(http.post).toHaveBeenCalledWith('/api/device-delete', { deviceId: '2001' });
    await waitFor(() => expect(navigate).toHaveBeenCalledWith('/devices', { replace: true }));
    expect(router.leavePending).toBe(false);
    expect(inventoryHttp.get).toHaveBeenCalledTimes(2);
  });

  it('lists what still uses a device the Hub refused to delete, each with where to fix it', async () => {
    setup('2001', async () => {
      throw new HubError('http', 'Device is in use', {
        status: 409,
        data: {
          users: [
            { type: 'activity', id: '10', name: 'Watch TV', fields: ['startSequence'] },
            { type: 'bt_remote_map', count: 2 },
          ],
        },
      });
    });
    await userEvent.click(await screen.findByRole('button', { name: 'Delete device' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog', { name: 'Delete TV?' })).getByRole('button', {
        name: 'Delete',
      }),
    );

    const dialog = await screen.findByRole('alertdialog', { name: 'TV is still in use' });
    expect(
      within(dialog).getByRole('link', { name: 'Activity Watch TV: turn-on steps' }),
    ).toHaveAttribute('href', '#/activities/10/edit');
    expect(within(dialog).getByRole('link', { name: 'Bluetooth remote: 2 keys' })).toHaveAttribute(
      'href',
      '#/settings/remotes/b25',
    );
  });
});

describe('DeviceSettingsScreen, Bluetooth', () => {
  it('shows the linked host, and links the device to another paired host', async () => {
    const { http, inventoryHttp } = setup('2002');

    expect(await screen.findByText('AA:BB:CC:DD:EE:FF · Connected')).toBeTruthy();
    await userEvent.selectOptions(
      screen.getByRole('combobox', { name: 'Link to a paired host' }),
      'Television',
    );
    await userEvent.click(screen.getByRole('button', { name: 'Link' }));

    expect(http.post).toHaveBeenCalledWith('/api/bt-link-device', {
      deviceId: '2002',
      bdaddr: 'AA:BB:CC:DD:EE:01',
    });
    await waitFor(() => expect(inventoryHttp.get).toHaveBeenCalledTimes(2));
  });

  it('disconnects the connected host', async () => {
    const { http, snackbar } = setup('2002');
    await userEvent.click(await screen.findByRole('button', { name: 'Disconnect' }));

    expect(http.post).toHaveBeenCalledWith('/api/bt-disconnect', { bdaddr: 'AA:BB:CC:DD:EE:FF' });
    expect(snackbar.show).toHaveBeenCalledWith('Media Player disconnected.');
    // What the action changed is read again.
    await waitFor(() =>
      expect(http.get.mock.calls.filter(([path]) => path === '/api/bt-status')).toHaveLength(2),
    );
  });

  it('connects a linked host that is not connected', async () => {
    const { http, snackbar } = setup('2002', undefined, (device) => ({
      ...device,
      bdaddr: 'AA:BB:CC:DD:EE:01',
    }));
    await userEvent.click(await screen.findByRole('button', { name: 'Connect' }));

    expect(http.post).toHaveBeenCalledWith('/api/bt-connect', { bdaddr: 'AA:BB:CC:DD:EE:01' });
    expect(snackbar.show).toHaveBeenCalledWith('Connecting to Television…');
    expect(screen.queryByRole('button', { name: 'Disconnect' })).toBeNull();
  });

  /** A device linked to the fixture's host that is not connected, with a wait of its own. */
  const unconnected = (device: Device): Device => ({
    ...device,
    bdaddr: 'AA:BB:CC:DD:EE:01',
    btReconnectDelaySec: 9,
  });

  /** Makes the Bluetooth status read every host connected once `connect` is called. */
  function hostConnects(http: ReturnType<typeof setup>['http']): () => void {
    let connected = false;
    const read = http.get.getMockImplementation()!;
    http.get.mockImplementation(async (path: string) =>
      path === '/api/bt-status' && connected
        ? {
            ...btStatusFixture,
            hosts: btStatusFixture.hosts.map((host) => ({ ...host, connected: true })),
          }
        : read(path),
    );
    return () => (connected = true);
  }

  /** Opens the measure and starts it with the TV's PowerOn as the wake command. */
  async function startMeasure() {
    await userEvent.click(await screen.findByRole('button', { name: 'Measure the delay' }));
    const sheet = within(screen.getByRole('dialog', { name: 'Measure the delay' }));
    await userEvent.selectOptions(
      sheet.getByRole('combobox', { name: 'Command that wakes it' }),
      '2001:PowerOn',
    );
    await userEvent.click(sheet.getByRole('button', { name: 'Start' }));
    return sheet;
  }

  const result = (sheet: ReturnType<typeof within>) =>
    sheet.findByRole('button', { name: /^Use \d+ s$/ }, { timeout: 3000 });

  it('measures the reconnect delay with the wake command, and applies both to the form', async () => {
    const { http, snackbar } = setup('2002', undefined, unconnected);
    const connect = hostConnects(http);
    const sheet = await startMeasure();
    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '2001',
      command: 'PowerOn',
      live: true,
    });
    connect();

    const apply = await result(sheet);
    const delay = Number(/\d+/.exec(apply.textContent ?? '')![0]);
    await userEvent.click(apply);

    expect(screen.queryByRole('dialog', { name: 'Measure the delay' })).toBeNull();
    expect(snackbar.show).toHaveBeenCalledWith(`Wait set to ${delay} s. Save to keep it.`);
    await userEvent.click(save());
    expect(http.post).toHaveBeenLastCalledWith('/api/device-save', {
      deviceId: '2002',
      btReconnectDelaySec: delay,
      btTriggerDeviceId: '2001',
      btTriggerCommandName: 'PowerOn',
    });
  });

  it('keeps a measure running while the device list is read again', async () => {
    const { http, inventory, devices } = setup('2002', undefined, unconnected);
    const connect = hostConnects(http);
    const sheet = await startMeasure();

    // Another client's change: every read gives new device objects, this one unchanged.
    const index = devices.findIndex((device) => device.id === '2002');
    devices[index] = { ...devices[index] };
    await inventory.load();
    connect();

    expect(await result(sheet)).toBeInTheDocument();
    expect(sheet.getByRole('combobox', { name: 'Command that wakes it' })).toHaveValue(
      '2001:PowerOn',
    );
  });

  it('stops a measure on Cancel', async () => {
    const { http } = setup('2002', undefined, unconnected);
    const connect = hostConnects(http);
    const sheet = await startMeasure();

    await userEvent.click(sheet.getByRole('button', { name: 'Cancel' }));
    connect();

    expect(sheet.getByRole('button', { name: 'Start' })).toBeEnabled();
    // Twice the status poll: a measure still running would have seen the host by then.
    await new Promise((resolve) => setTimeout(resolve, 1000));
    expect(sheet.queryByRole('button', { name: /^Use \d+ s$/ })).toBeNull();
  });

  it('measures only from a host that is not connected, which the sheet can disconnect', async () => {
    const { http } = setup('2002');
    await userEvent.click(await screen.findByRole('button', { name: 'Measure the delay' }));
    const sheet = within(screen.getByRole('dialog', { name: 'Measure the delay' }));

    expect(sheet.getByRole('button', { name: 'Start' })).toBeDisabled();
    await userEvent.click(sheet.getByRole('button', { name: 'Disconnect' }));
    expect(http.post).toHaveBeenCalledWith('/api/bt-disconnect', { bdaddr: 'AA:BB:CC:DD:EE:FF' });
  });

  it('unlinks the host after asking', async () => {
    const { http } = setup('2002');
    await userEvent.click(await screen.findByRole('button', { name: 'Unlink' }));

    await userEvent.click(
      within(screen.getByRole('alertdialog', { name: 'Unlink Media Player?' })).getByRole(
        'button',
        {
          name: 'Unlink',
        },
      ),
    );

    expect(http.post).toHaveBeenCalledWith('/api/bt-link-device', { deviceId: '2002', bdaddr: '' });
  });

  it('pairs a new host for this device, with no device to choose, and the pages it gets', async () => {
    const { http } = setup('2002');
    await screen.findByRole('button', { name: 'Start pairing' });
    expect(screen.queryByRole('combobox', { name: 'Device' })).toBeNull();

    // The HID pages the host gets (docs/UI_INVENTORY.md 8.08), as on Settings, Bluetooth.
    await userEvent.click(screen.getByRole('button', { name: 'Mouse' }));
    await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));

    expect(http.post).toHaveBeenCalledWith(
      '/api/bt-pairing',
      expect.objectContaining({
        enable: true,
        deviceId: '2002',
        profile: 'keyboard',
        pages: ['keyboard', 'media'],
      }),
    );
  });

  it.each([
    [{ btTriggerCommandName: 'PowerOn' }, 'PowerOn on any device'],
    [{ btTriggerDeviceId: '9999', btTriggerCommandName: 'PowerOn' }, 'Deleted device · PowerOn'],
    // The older one-field form may name the device: the Hub matches it by name too.
    [{ btTriggerCommandName: 'TV:PowerOn' }, 'TV · PowerOn'],
  ])('shows a stored trigger the list does not offer', async (stored, shown) => {
    setup('2002', undefined, (device) => ({ ...device, ...stored }));

    const trigger = await screen.findByRole('combobox', { name: 'Reconnect after' });
    expect(trigger).toHaveDisplayValue(shown);
    expect(save()).toBeDisabled();
  });

  it('holds the reconnect wait and duration to the legacy limits, and turns reconnecting off', async () => {
    const { http } = setup('2002');
    await screen.findByRole('combobox', { name: 'Reconnect after' });
    await setNumber('Wait before reconnecting (s)', 999);
    await setNumber('Keep trying for (s)', 999);
    await userEvent.click(save());

    expect(http.post).toHaveBeenLastCalledWith('/api/device-save', {
      deviceId: '2002',
      btReconnectDelaySec: 60,
      btReconnectDurationSec: 120,
    });

    await waitFor(() => expect(save()).toBeDisabled());
    await userEvent.click(screen.getByRole('switch', { name: /Reconnect by itself/ }));
    expect(screen.queryByRole('combobox', { name: 'Reconnect after' })).toBeNull();
    await userEvent.click(save());

    expect(http.post).toHaveBeenLastCalledWith('/api/device-save', {
      deviceId: '2002',
      btAutoReconnect: 0,
    });
  });

  it('links to the Bluetooth HID code reference in a new tab', async () => {
    setup('2002');

    const link = await screen.findByRole('link', { name: /Bluetooth HID codes/ });
    expect(link).toHaveAttribute(
      'href',
      'https://github.com/Harmony-NG/harmony-ng/blob/main/docs/BLUETOOTH_HID_CODES.md',
    );
    expect(link).toHaveAttribute('target', '_blank');
    expect(link).toHaveAttribute('rel', expect.stringContaining('noopener'));
  });

  it('saves the reconnect settings and the command that wakes the host', async () => {
    const { http } = setup('2002');
    const trigger = await screen.findByRole('combobox', { name: 'Reconnect after' });
    await userEvent.selectOptions(trigger, '2001:PowerOn');
    // A closed select shows the option alone: it names the device. An offered one is listed once.
    expect(trigger).toHaveDisplayValue('TV · PowerOn');
    const options = within(trigger).getAllByRole<HTMLOptionElement>('option');
    expect(options.filter((option) => option.value === '2001:PowerOn')).toHaveLength(1);
    await setNumber('Wait before reconnecting (s)', 5);
    await userEvent.click(save());

    expect(http.post).toHaveBeenCalledWith('/api/device-save', {
      deviceId: '2002',
      btReconnectDelaySec: 5,
      btTriggerDeviceId: '2001',
      btTriggerCommandName: 'PowerOn',
    });
  });
});
