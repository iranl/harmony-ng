import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import type {
  BtRemoteMap,
  BtRemoteStatus,
  ButtonEvent,
  Device,
  RfStatus,
} from '../../../lib/services/types';
import { activitiesFixture } from '../../../test/fixtures/activities';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import { rfStatusFixture } from '../../../test/fixtures/rfStatus';
import { holdNextCall, mockHubHttp } from '../../../test/mock-hub-http';
import BtRemoteScreen from './BtRemoteScreen.svelte';

const devices = inventoryFixture.devices as Device[];

const storedMap: BtRemoteMap = {
  remote: { name: 'Homatics B25', bdaddr: '11:22:33:44:55:66' },
  activities: {
    '-1': { power: { action: 'activity_stop' } },
    '1001': { vol_up: { action: 'passthrough_bt', command: 'KEY_VOLUMEUP' } },
  },
};

const paired: BtRemoteStatus = {
  ok: true,
  running: true,
  state: 'ready',
  bdaddr: '11:22:33:44:55:66',
  remote: { connected: true, addr: '11:22:33:44:55:66' },
};

interface Hub {
  status: BtRemoteStatus;
  map: BtRemoteMap;
  rf: RfStatus;
  /** The RF slots' maps by slot, as `hub_rf` stores them; a slot without one answers no mappings. */
  slotMaps?: Record<number, unknown>;
}

/** A Hub whose `hub_rf` has no remote paired. */
const noRf = { running: false, slots: [] } as unknown as RfStatus;

function setup(
  start: Partial<Hub> = {},
  fail?: string,
  failPost?: string,
  params: Record<string, string> = {},
  more: Device[] = [],
) {
  const hub: Hub = { status: paired, map: storedMap, rf: noRf, ...start };
  const http = mockHubHttp(
    async (path: string) => {
      if (path === '/api/remote-status') return hub.status;
      if (path === '/api/rf/status') return hub.rf;
      const slot = /^\/api\/rf-mapping\?slot=(\d)$/.exec(path)?.[1];
      if (slot) return hub.slotMaps?.[Number(slot)] ?? { ok: true, mappings: [] };
      if (fail) throw new Error(fail);
      return path === '/api/activities' ? activitiesFixture : hub.map;
    },
    async (path: string, body?: unknown) => {
      if (path === failPost) throw new Error('HTTP 500');
      if (path === '/api/remote-mapping-save') hub.map = body as BtRemoteMap;
      const slot = /^\/api\/rf-mapping-save\?slot=(\d)$/.exec(path)?.[1];
      if (slot) hub.slotMaps = { ...hub.slotMaps, [Number(slot)]: body };
      return { ok: true };
    },
  );
  const snackbar = { show: vi.fn(() => 0) };
  const events = $state({ lastButton: null as ButtonEvent | null });
  const props = {
    params,
    http,
    hub: events,
    inventory: { devices: [...devices, ...more], follow: () => {} },
    snackbar,
    pollMs: 60_000,
    hubUrl: 'http://192.168.1.1:8089',
    session: { status: 'signed-in' as const },
  };
  const router = createRouter();
  render(BtRemoteScreen, { props, context: routerContext(router) });
  return { hub, events, http, router, snackbar };
}

let seq = 0;
/** A key of the Bluetooth remote, as hub_btstack posts it (docs/API.md 5.3). */
const btPress = (button: string, source = 'bt_remote'): ButtonEvent => ({
  type: 'button',
  seq: ++seq,
  ts: 1,
  button,
  action: 'press',
  source,
});

const key = (name: string | RegExp) =>
  within(screen.getByRole('group', { name: 'Remote keys' })).getByRole('button', {
    name,
  });
const otherKey = (name: string | RegExp) =>
  within(screen.getByRole('group', { name: 'Other keys' })).getByRole('button', { name });

describe('BtRemoteScreen', () => {
  it('opens on the activity of the address, and hands it to the tab of another remote', async () => {
    const { router } = setup({ rf: rfStatusFixture as RfStatus }, undefined, undefined, {
      activity: '1001',
    });
    const navigate = vi.spyOn(router, 'navigate').mockResolvedValue();
    await userEvent.click(await screen.findByRole('tab', { name: 'Ultimate' }));
    expect(navigate).toHaveBeenCalledWith('/settings/remotes/1/buttons/1001', {
      replace: true,
      keepFocus: false,
    });
    await waitFor(() => expect(screen.getByLabelText('Activity')).toHaveValue('1001'));
  });

  it('opens on no activity when the Hub no longer has the address’s, without tabs when alone', async () => {
    setup({}, undefined, undefined, { activity: 'gone' });
    await waitFor(() => expect(screen.getByLabelText('Activity')).toHaveValue('-1'));
    expect(screen.queryByRole('tablist', { name: 'Remotes' })).toBeNull();
  });

  it('shows the paired remote, its link and its state', async () => {
    setup();
    const status = screen.getByRole('list', { name: 'Remote' });
    await waitFor(() => expect(status).toHaveTextContent('11:22:33:44:55:66'));
    expect(status).toHaveTextContent('Homatics B25');
    expect(status).toHaveTextContent('Connected');
    expect(status).toHaveTextContent('Ready');
  });

  it('says when no remote is paired', async () => {
    setup({ status: { state: 'idle', running: true }, map: { activities: {} } });
    const status = screen.getByRole('list', { name: 'Remote' });
    await waitFor(() => expect(status).toHaveTextContent('Idle'));
    expect(status).toHaveTextContent('Not paired');
  });

  it('scans, stops the scan, and pairs the remote chosen', async () => {
    const { hub, http } = setup({ status: { state: 'standby', running: true } });
    hub.status = { state: 'scanning', running: true, scanning: true, devices: [] };
    await userEvent.click(await screen.findByRole('button', { name: 'Scan for remotes' }));
    expect(await screen.findByRole('progressbar', { name: /Scanning/ })).toBeInTheDocument();

    hub.status = {
      state: 'standby',
      running: true,
      scanning: false,
      devices: [
        { addr: '11:22:33:44:55:01', name: 'B25', rssi: -60, pairing: true },
        { addr: '11:22:33:44:55:02', name: 'B25', rssi: -80, pairing: true },
      ],
    };
    await userEvent.click(screen.getByRole('button', { name: 'Stop the scan' }));
    expect(await screen.findByText('2 remotes found: choose one, then pair.')).toBeInTheDocument();

    const pair = screen.getByRole('button', { name: 'Pair' });
    expect(pair).toBeDisabled();
    await userEvent.click(screen.getByRole('radio', { name: 'B25 · 11:22:33:44:55:02 · -80 dBm' }));
    await userEvent.click(pair);

    expect(http.post.mock.calls).toEqual([
      ['/api/remote-scan'],
      ['/api/remote-scan-stop'],
      ['/api/remote-pair', { bdaddr: '11:22:33:44:55:02' }],
    ]);
    expect(screen.getByText(/Pairing with 11:22:33:44:55:02/)).toBeInTheDocument();
  });

  it('unpairs the remote once confirmed, and keeps the key map', async () => {
    const remote = { name: 'Bedroom remote', bdaddr: '11:22:33:44:55:66' };
    const { hub, http } = setup({ map: { ...storedMap, remote } });
    await screen.findByText('Bedroom remote');
    await userEvent.click(await screen.findByRole('button', { name: 'Unpair' }));
    const dialog = within(screen.getByRole('alertdialog', { name: 'Unpair Bedroom remote?' }));
    expect(http.post).not.toHaveBeenCalled();

    hub.status = { state: 'standby', running: true };
    await userEvent.click(dialog.getByRole('button', { name: 'Unpair' }));
    expect(http.post.mock.calls).toEqual([['/api/remote-unpair']]);
    const status = screen.getByRole('list', { name: 'Remote' });
    await waitFor(() => expect(status).toHaveTextContent('Not paired'));
    expect(status).toHaveTextContent('Bedroom remote');
    expect(screen.getByText(/^Remote unpaired/)).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Unpair' })).not.toBeInTheDocument();
    expect(key('Power: Turn off')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Save mappings' })).toBeDisabled();
  });

  it('keeps the remote when the unpair fails, and offers it again', async () => {
    // the status names no remote: the address shown is the one of the editor's copy
    const status = { state: 'idle', running: true };
    const { hub, snackbar } = setup({ status }, undefined, '/api/remote-unpair');
    await userEvent.click(await screen.findByRole('button', { name: 'Unpair' }));
    const dialog = within(screen.getByRole('alertdialog', { name: 'Unpair Homatics B25?' }));
    await userEvent.click(dialog.getByRole('button', { name: 'Unpair' }));
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith('Bluetooth remote: HTTP 500', expect.anything()),
    );
    expect(screen.getByRole('list', { name: 'Remote' })).toHaveTextContent('11:22:33:44:55:66');
    expect(screen.queryByText(/^Remote unpaired/)).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Unpair' })).toBeEnabled();
    expect(screen.getByRole('button', { name: 'Save mappings' })).toBeDisabled();
    expect(hub.map).toEqual(storedMap);
  });

  it('offers no unpair while the Bluetooth service is off: the Hub would not forget it', async () => {
    setup({ status: { ...paired, running: false } });
    await waitFor(() => expect(screen.getByRole('button', { name: 'Unpair' })).toBeDisabled());
  });

  it('offers no unpair when no remote is paired', async () => {
    setup({ status: { state: 'idle', running: true }, map: { activities: {} } });
    await screen.findByText('Idle');
    expect(screen.queryByRole('button', { name: 'Unpair' })).not.toBeInTheDocument();
  });

  it('groups all supported keys, each saying what it does in the activity chosen', async () => {
    setup();
    const keys = within(await screen.findByRole('group', { name: 'Remote keys' }));
    expect(keys.getAllByRole('button')).toHaveLength(55);
    expect(
      within(keys.getByRole('group', { name: 'Navigation' })).getByRole('button', {
        name: /^Settings:/,
      }),
    ).toBeVisible();
    await waitFor(() => expect(key('Power: Turn off')).toBeInTheDocument());
    expect(key('Volume up: not mapped')).toBeInTheDocument();

    await userEvent.selectOptions(screen.getByLabelText('Activity'), '1001');
    expect(key('Power: Turn off, from no activity')).toBeInTheDocument();
    expect(key('Volume up: Other action (passthrough_bt)')).toBeInTheDocument();
  });

  it('maps Favourites from Other keys', async () => {
    const { hub } = setup();
    const others = within(await screen.findByRole('group', { name: 'Other keys' }));
    expect(others.getByRole('button', { name: /^Profile:/ })).toBeVisible();
    await waitFor(() => expect(otherKey('Favourites: not mapped')).toBeInTheDocument());

    await userEvent.click(otherKey(/^Favourites/));
    const sheet = within(screen.getByRole('dialog', { name: 'Key: Favourites' }));
    await userEvent.selectOptions(sheet.getByLabelText('Action'), 'activity_stop');
    await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));
    expect(otherKey('Favourites: Turn off')).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
    await waitFor(() =>
      expect(hub.map.activities?.['-1']?.faves).toEqual({ action: 'activity_stop' }),
    );
  });

  it('lights the key pressed on the remote and opens it when no key is open', async () => {
    const { events } = setup();
    await waitFor(() => expect(key('Power: Turn off')).toBeInTheDocument());
    expect(await screen.findByText('Press a key on the remote to find it here.')).toBeTruthy();

    // A command a client sent gives a button event too: it is not a key of the remote.
    events.lastButton = btPress('faves', 'api');
    await Promise.resolve();
    expect(otherKey(/^Favourites/)).not.toHaveClass('pressed');
    expect(screen.queryByRole('dialog')).toBeNull();

    events.lastButton = btPress('faves');
    await waitFor(() => expect(otherKey(/^Favourites/)).toHaveClass('pressed'));
    expect(screen.getByRole('dialog', { name: 'Key: Favourites' })).toBeInTheDocument();
    expect(screen.getByText('Last pressed on the remote: Favourites')).toBeTruthy();

    // With a key open, a press lights the key and leaves the open one as it is.
    events.lastButton = btPress('power');
    await waitFor(() => expect(key(/^Power/)).toHaveClass('pressed'));
    expect(screen.getByRole('dialog', { name: 'Key: Favourites' })).toBeInTheDocument();
    expect(screen.getByText('Last pressed on the remote: Power: Turn off')).toBeTruthy();
  });

  it('shows a key the Hub has no name for when it is pressed, and maps it', async () => {
    const { events, hub } = setup();
    await waitFor(() => expect(key('Power: Turn off')).toBeInTheDocument());
    expect(screen.queryByRole('button', { name: /^Consumer/ })).toBeNull();

    // An app's event is no key of the remote, and a name of another form is no key either: the Hub
    // writes and looks up four lower-case digits.
    events.lastButton = btPress('consumer_0x00ab', 'api');
    await Promise.resolve();
    for (const name of ['consumer_0xAB', 'consumer_0x00AB']) {
      events.lastButton = btPress(name);
      await Promise.resolve();
    }
    expect(screen.queryByRole('button', { name: /^Consumer/ })).toBeNull();

    events.lastButton = btPress('consumer_0x00ab');
    const sheet = within(await screen.findByRole('dialog', { name: 'Key: Consumer 0x00AB' }));
    expect(otherKey('Consumer 0x00AB: not mapped')).toHaveClass('pressed');
    expect(screen.getByText('Last pressed on the remote: Consumer 0x00AB')).toBeTruthy();
    await userEvent.selectOptions(sheet.getByLabelText('Action'), 'activity_stop');
    await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));
    expect(otherKey('Consumer 0x00AB: Turn off')).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
    await waitFor(() =>
      expect(hub.map.activities?.['-1']?.consumer_0x00ab).toEqual({ action: 'activity_stop' }),
    );
  });

  it('lists the keys without a name that the map has, in any activity or layer, once', async () => {
    const stop = { action: 'activity_stop' };
    setup({
      map: {
        activities: {
          '-1': { consumer_0x01fd: stop, consumer_0x00AB: stop },
          '1001': { consumer_0x01fd: stop },
        },
        layers: { menu: { consumer_0x002d: stop } },
      },
    });
    await waitFor(() => expect(otherKey('Consumer 0x01FD: Turn off')).toBeInTheDocument());
    const names = screen
      .getAllByRole('button', { name: /^Consumer/ })
      .map((each) => each.getAttribute('aria-label'));
    expect(names).toEqual(['Consumer 0x002D: not mapped', 'Consumer 0x01FD: Turn off']);

    // A cleared key keeps its place, so it can be mapped again.
    await userEvent.click(otherKey(/^Consumer 0x01FD/));
    await userEvent.click(screen.getByRole('button', { name: 'Clear key' }));
    expect(otherKey('Consumer 0x01FD: not mapped')).toBeInTheDocument();
  });

  it('keeps the keys without a name listed when another is pressed, and after a save', async () => {
    const { events, hub, snackbar } = setup({
      map: { activities: { '-1': { consumer_0x01fd: { action: 'activity_stop' } } } },
    });
    await waitFor(() => expect(otherKey('Consumer 0x01FD: Turn off')).toBeInTheDocument());

    events.lastButton = btPress('consumer_0x00ab');
    await waitFor(() => expect(otherKey('Consumer 0x00AB: not mapped')).toHaveClass('pressed'));
    expect(otherKey('Consumer 0x01FD: Turn off')).toBeInTheDocument();
    await userEvent.keyboard('{Escape}');

    await userEvent.click(otherKey(/^Consumer 0x01FD/));
    await userEvent.click(screen.getByRole('button', { name: 'Clear key' }));
    await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
    await waitFor(() => expect(snackbar.show).toHaveBeenCalled());
    expect(hub.map.activities?.['-1']).toEqual({});
    expect(otherKey('Consumer 0x01FD: not mapped')).toBeInTheDocument();
    expect(otherKey('Consumer 0x00AB: not mapped')).toBeInTheDocument();
  });

  it('shows a key saved under its generic name once, under the name it has now', async () => {
    const { hub, events } = setup({
      map: { activities: { '-1': { consumer_0x00e9: { action: 'activity_stop' } } } },
    });
    await waitFor(() => expect(key('Volume up: Turn off')).toBeInTheDocument());
    expect(screen.queryByRole('button', { name: /^Consumer/ })).toBeNull();

    events.lastButton = btPress('consumer_0x00e9');
    await waitFor(() => expect(key(/^Volume up/)).toHaveClass('pressed'));
    await userEvent.click(screen.getByRole('button', { name: 'Clear key' }));
    expect(key('Volume up: not mapped')).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
    await waitFor(() => expect(hub.map.activities?.['-1']).toEqual({}));
  });

  it('waits for the save before leaving, without asking', async () => {
    const { http, router } = setup();
    await waitFor(() => expect(key('Power: Turn off')).toBeInTheDocument());
    await userEvent.click(key(/^Power/));
    await userEvent.click(screen.getByRole('button', { name: 'Clear key' }));
    const answer = holdNextCall(http.post);
    await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
    await router.navigate('/remote');
    expect(router.leavePending).toBe(false);
    expect(router.path).toBe('/');

    answer();
    await waitFor(() => expect(router.path).toBe('/remote'));
  });

  it('maps keys to a device command, an activity and Turn off, then saves and reads back', async () => {
    const { hub, http, snackbar } = setup();
    const save = screen.getByRole('button', { name: 'Save mappings' });
    await waitFor(() => expect(key('Power: Turn off')).toBeInTheDocument());
    expect(save).toBeDisabled();

    // A combined device's command keeps its id and transport.
    await userEvent.click(key(/^Volume up/));
    let sheet = within(screen.getByRole('dialog', { name: 'Key: Volume up' }));
    await userEvent.selectOptions(sheet.getByLabelText('Action'), 'device_cmd');
    await userEvent.selectOptions(sheet.getByLabelText('Device'), '2004');
    await userEvent.selectOptions(sheet.getByLabelText('Command'), 'Play (ir)');
    await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));
    expect(key('Volume up: Play on Receiver')).toBeInTheDocument();

    await userEvent.click(key(/^Home/));
    sheet = within(screen.getByRole('dialog', { name: 'Key: Home' }));
    await userEvent.selectOptions(sheet.getByLabelText('Action'), 'activity_start');
    await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));
    expect(sheet.getByText('Choose an activity.')).toBeInTheDocument();
    await userEvent.selectOptions(sheet.getByLabelText('Activity to start'), '1002');
    await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));

    await userEvent.click(key(/^Power/));
    await userEvent.click(screen.getByRole('button', { name: 'Clear key' }));
    expect(key('Power: not mapped')).toBeInTheDocument();

    await userEvent.click(key(/^Mute/));
    sheet = within(screen.getByRole('dialog', { name: 'Key: Mute' }));
    await userEvent.selectOptions(sheet.getByLabelText('Action'), 'Turn off');
    await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));
    expect(key('Mute: Turn off')).toBeInTheDocument();

    // Pairing another remote meanwhile wrote its address into the Hub's file.
    hub.map = { ...hub.map, remote: { name: 'Homatics B25', bdaddr: '11:22:33:44:55:77' } };
    await userEvent.click(save);

    await waitFor(() => expect(snackbar.show).toHaveBeenCalledWith('Mappings saved on the Hub.'));
    expect(http.post.mock.calls).toEqual([
      [
        '/api/remote-mapping-save',
        {
          remote: { name: 'Homatics B25', bdaddr: '11:22:33:44:55:77' },
          activities: {
            '-1': {
              vol_up: {
                action: 'device_cmd',
                deviceId: '2004',
                command: 'Play',
                commandId: 'c_00000002',
                transport: 'ir',
              },
              home: { action: 'activity_start', activityId: '1002' },
              mute: { action: 'activity_stop' },
            },
            '1001': storedMap.activities!['1001'],
          },
        },
      ],
    ]);
    expect(http.get.mock.calls.filter(([path]) => path === '/api/remote-mapping')).toHaveLength(3);
    expect(save).toBeDisabled();
  });

  it('names a key with the step it changes a slider by', async () => {
    const dim = { action: 'device_cmd', deviceId: '3009', command: 'Brightness', by: -5 };
    const lamp: Device = {
      id: '3009',
      name: 'Lamp',
      type: 'HomeAssistant',
      commands: [{ name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } }],
    };
    const map = { activities: { '-1': { vol_down: dim, vol_up: { ...dim, by: 5 } } } };
    setup({ map }, undefined, undefined, {}, [lamp]);
    await waitFor(() => expect(key('Volume up: Brightness +5 % on Lamp')).toBeInTheDocument());
    expect(key('Volume down: Brightness -5 % on Lamp')).toBeInTheDocument();
  });

  it("keeps a key's fixed value when it is applied again, not on another command", async () => {
    // docs/API.md 12.4: only the same device and command, on a combined device the same slot
    const valued = {
      action: 'device_cmd',
      deviceId: '2004',
      command: 'Play',
      commandId: 'c_00000001',
      transport: 'tcp',
      value: 40,
    };
    const { http } = setup({
      map: { ...storedMap, activities: { '-1': { vol_up: valued, mute: valued } } },
    });
    await waitFor(() => expect(key('Volume up: Play on Receiver')).toBeInTheDocument());

    await userEvent.click(key(/^Volume up/));
    let sheet = within(screen.getByRole('dialog', { name: 'Key: Volume up' }));
    expect(sheet.getByLabelText('Command')).toHaveValue('0');
    await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));

    await userEvent.click(key(/^Mute/));
    sheet = within(screen.getByRole('dialog', { name: 'Key: Mute' }));
    await userEvent.selectOptions(sheet.getByLabelText('Command'), 'Play (ir)');
    await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));

    await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
    await waitFor(() => expect(http.post).toHaveBeenCalled());
    const saved = http.post.mock.calls[0][1] as BtRemoteMap;
    expect(saved.activities?.['-1']).toEqual({
      vol_up: valued,
      mute: {
        action: 'device_cmd',
        deviceId: '2004',
        command: 'Play',
        commandId: 'c_00000002',
        transport: 'ir',
      },
    });
  });

  it('keeps a key whose action this app does not edit', async () => {
    setup();
    await userEvent.selectOptions(await screen.findByLabelText('Activity'), '1001');
    await waitFor(() => expect(key(/^Volume up: Other action/)).toBeInTheDocument());
    await userEvent.click(key(/^Volume up/));
    const sheet = within(screen.getByRole('dialog', { name: 'Key: Volume up' }));
    expect(sheet.getByLabelText('Action')).toHaveValue('other');
    await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));
    expect(screen.getByRole('button', { name: 'Save mappings' })).toBeDisabled();
  });

  it('auto-maps a device for the activity, to review before saving', async () => {
    const { http, snackbar } = setup();
    await waitFor(() => expect(key('Power: Turn off')).toBeInTheDocument());
    const device = screen.getAllByLabelText('Device').at(-1)!;
    await userEvent.selectOptions(device, '2002');
    await userEvent.click(screen.getByRole('button', { name: 'Auto-map' }));

    expect(snackbar.show).toHaveBeenCalledWith('2 keys mapped: check them, then save.');
    expect(key('Power: PowerToggle on Media Player')).toBeInTheDocument();
    expect(key('OK: KEY_ENTER on Media Player')).toBeInTheDocument();
    expect(http.post).not.toHaveBeenCalled();
    expect(screen.getByRole('button', { name: 'Save mappings' })).toBeEnabled();
  });

  it('clears every key in the editor once confirmed, and saves the empty map', async () => {
    const { http, snackbar } = setup();
    await waitFor(() => expect(key('Power: Turn off')).toBeInTheDocument());
    const dialog = () => within(screen.getByRole('alertdialog', { name: 'Clear every key?' }));
    await userEvent.click(screen.getByRole('button', { name: 'Clear map' }));
    await userEvent.click(dialog().getByRole('button', { name: 'Cancel' }));
    expect(key('Power: Turn off')).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Clear map' }));
    await userEvent.click(dialog().getByRole('button', { name: 'Clear map' }));
    expect(key('Power: not mapped')).toBeInTheDocument();
    expect(snackbar.show).toHaveBeenCalledWith(
      'Map cleared in the editor: save to apply it on the Hub.',
    );
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
    // Every activity's keys go, the remote stays pinned.
    await waitFor(() =>
      expect(http.post).toHaveBeenCalledWith('/api/remote-mapping-save', {
        remote: storedMap.remote,
        activities: {},
      }),
    );
    await userEvent.selectOptions(screen.getByLabelText('Activity'), '1001');
    expect(key('Volume up: not mapped')).toBeInTheDocument();
  });

  describe('key layers', () => {
    const press = (command: string) => ({ action: 'device_cmd', deviceId: '2002', command });
    /** Chooses the activity, and asks for its layers when the map has none to show yet. */
    const openLayers = async (activity = '1001') => {
      await waitFor(() => expect(key(/^Power/)).toBeInTheDocument());
      await userEvent.selectOptions(screen.getByLabelText('Activity'), activity);
      const ask = screen.queryByRole('button', { name: 'Key layers' });
      if (ask) await userEvent.click(ask);
    };
    const layerList = () => screen.getByLabelText('Key layer');
    const BASE = 'Default';
    const sheetOf = (name: string) => within(screen.getByRole('dialog', { name: `Key: ${name}` }));
    /** The lines of "Turned on by" under the layer shown. */
    const turnedOnBy = () =>
      within(screen.getByRole('list', { name: 'Turned on by' }))
        .getAllByRole('listitem')
        .map((item) => item.textContent?.trim());
    const toggle = (layer?: string) => ({
      action: 'layer_toggle',
      ...(layer ? { layer } : {}),
      on: { deviceId: '2002', command: 'KEY_ENTER' },
    });
    /** The Companion in slot 2 of the fixture, alone. */
    const oneRemote = {
      ...rfStatusFixture,
      slots: [rfStatusFixture.slots[1]],
    } as unknown as RfStatus;
    const companionMap = {
      activities: { '1001': { Guide: toggle(), Red: toggle('tv') } },
      layers: { '1001': { DirectionUp: press('Up') }, tv: { Menu: press('Menu') } },
    };

    it('lists a named key and its generic toggle once', async () => {
      setup({ map: { activities: { '1001': { consumer_0x00e9: toggle(), vol_up: toggle() } } } });
      await openLayers();
      await userEvent.selectOptions(layerList(), 'Activity layer');
      expect(turnedOnBy()).toEqual(['Volume up on this remote']);
    });

    it('omits a generic toggle overridden by a named command', async () => {
      setup({
        map: {
          activities: {
            '1001': { vol_up: press('Up'), consumer_0x00e9: toggle(), settings: toggle() },
          },
        },
      });
      await openLayers();
      await userEvent.selectOptions(layerList(), 'Activity layer');
      expect(turnedOnBy()).toEqual(['Settings on this remote']);
    });

    it('shows no layers to a map without them until they are asked for', async () => {
      setup();
      await waitFor(() => expect(key(/^Power/)).toBeInTheDocument());
      // No activity: no layer comes on, so nothing mentions them.
      expect(screen.queryByRole('button', { name: 'Key layers' })).not.toBeInTheDocument();
      await userEvent.selectOptions(screen.getByLabelText('Activity'), '1001');
      expect(screen.queryByLabelText('Key layer')).not.toBeInTheDocument();
      expect(screen.queryByRole('button', { name: 'New layer' })).not.toBeInTheDocument();
      await userEvent.click(screen.getByRole('button', { name: 'Key layers' }));
      expect(layerList()).toHaveDisplayValue(BASE);
      // Off: the picture is the activity's, as before.
      expect(screen.queryByText('In this layer')).not.toBeInTheDocument();
      await userEvent.selectOptions(layerList(), 'Activity layer');
      expect(screen.getByText('In this layer')).toBeInTheDocument();
      // Another activity opens on its Default, its own keys.
      await userEvent.selectOptions(screen.getByLabelText('Activity'), '1002');
      expect(layerList()).toHaveDisplayValue(BASE);
      expect(screen.queryByText('In this layer')).not.toBeInTheDocument();
    });

    it("binds keys in an activity's own layer, and one to turn it on with", async () => {
      const { http } = setup();
      await openLayers();
      // Every activity has one to bind, though the map has no layer yet.
      await userEvent.selectOptions(layerList(), 'Activity layer');
      expect(screen.queryByRole('button', { name: 'Delete layer' })).not.toBeInTheDocument();
      expect(screen.queryByLabelText('Share layers with')).not.toBeInTheDocument();
      expect(key('Power: as in the activity')).toBeInTheDocument();
      // No Harmony remote: only a key of this remote turns the layer on, and none does yet.
      expect(turnedOnBy()).toEqual([
        'A key on this remote, once you set it to “Toggle key layer” in Default',
      ]);

      await userEvent.click(key(/^Up/));
      let sheet = sheetOf('Up');
      expect(sheet.getByText('Key layer: Activity layer (Watch TV)')).toBeInTheDocument();
      expect(sheet.getByLabelText('Action')).toHaveDisplayValue('As in the activity');
      await userEvent.selectOptions(sheet.getByLabelText('Action'), 'device_cmd');
      await userEvent.selectOptions(sheet.getByLabelText('Device'), '2002');
      await userEvent.selectOptions(sheet.getByLabelText('Command'), 'PowerToggle');
      await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));
      expect(key('Up: PowerToggle on Media Player')).toBeInTheDocument();

      await userEvent.click(key(/^Red/));
      await userEvent.selectOptions(sheetOf('Red').getByLabelText('Action'), 'Nothing');
      await userEvent.click(sheetOf('Red').getByRole('button', { name: 'Apply' }));
      expect(key('Red: Nothing')).toBeInTheDocument();

      // The toggle is the activity's, with a command as the layer comes on.
      await userEvent.selectOptions(layerList(), BASE);
      await userEvent.click(key(/^Settings/));
      sheet = sheetOf('Settings');
      await userEvent.selectOptions(sheet.getByLabelText('Action'), 'Toggle key layer');
      await userEvent.selectOptions(sheet.getByLabelText(/when turned on/), '2002');
      await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));
      expect(sheet.getByText('Choose a command.')).toBeInTheDocument();
      await userEvent.selectOptions(sheet.getByLabelText('Command'), 'KEY_ENTER');
      await userEvent.click(sheet.getByRole('button', { name: 'Apply' }));
      expect(key('Settings: Toggle key layer')).toBeInTheDocument();
      await userEvent.selectOptions(layerList(), 'Activity layer');
      expect(turnedOnBy()).toEqual(['Settings on this remote']);

      await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
      await waitFor(() => expect(http.post).toHaveBeenCalled());
      expect(http.post.mock.calls[0]).toEqual([
        '/api/remote-mapping-save',
        {
          ...storedMap,
          activities: {
            ...storedMap.activities,
            '1001': {
              ...storedMap.activities!['1001'],
              settings: {
                action: 'layer_toggle',
                on: { deviceId: '2002', command: 'KEY_ENTER' },
              },
            },
          },
          layers: {
            '1001': { up: press('PowerToggle'), red: { type: 'none', action: 'none' } },
          },
        },
      ]);
    });

    it('creates, renames and deletes a named layer, the keys that toggle it following', async () => {
      const { http } = setup();
      await openLayers();
      const create = async (name: string) => {
        await userEvent.type(screen.getByLabelText('New layer'), name);
        await userEvent.click(screen.getByRole('button', { name: 'Create' }));
      };
      await create('42');
      expect(screen.getByRole('alert')).toHaveTextContent(/^A layer name is 1 to 23 letters/);
      await userEvent.clear(screen.getByLabelText('New layer'));
      await create('kodi');
      expect(screen.queryByRole('alert')).not.toBeInTheDocument();
      expect(layerList()).toHaveDisplayValue('kodi');

      await userEvent.selectOptions(layerList(), BASE);
      await userEvent.click(key(/^Blue/));
      await userEvent.selectOptions(sheetOf('Blue').getByLabelText('Action'), 'Toggle key layer');
      await userEvent.selectOptions(sheetOf('Blue').getByLabelText('Target layer'), 'kodi');
      await userEvent.click(sheetOf('Blue').getByRole('button', { name: 'Apply' }));
      expect(key('Blue: Toggle key layer kodi')).toBeInTheDocument();

      await userEvent.selectOptions(layerList(), 'kodi');
      await userEvent.click(screen.getByRole('button', { name: 'Rename' }));
      const rename = within(screen.getByRole('dialog', { name: 'Rename the layer kodi' }));
      await userEvent.clear(rename.getByLabelText('Layer name'));
      await userEvent.type(rename.getByLabelText('Layer name'), 'media');
      await userEvent.click(rename.getByRole('button', { name: 'Rename' }));
      expect(layerList()).toHaveDisplayValue('media');

      await create('spare');
      await userEvent.click(screen.getByRole('button', { name: 'Delete layer' }));
      expect(layerList()).toHaveDisplayValue(BASE);

      await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
      await waitFor(() => expect(http.post).toHaveBeenCalled());
      const saved = http.post.mock.calls[0][1] as BtRemoteMap;
      expect(saved.layers).toEqual({ media: {} });
      expect(saved.activities?.['1001'].blue).toEqual({ action: 'layer_toggle', layer: 'media' });
    });

    it('shares the layers of the one Harmony remote, whose map gets the layers made here', async () => {
      const { hub, http } = setup({ rf: oneRemote, slotMaps: { 2: companionMap } });
      await openLayers();
      // Nothing to choose with one Harmony remote: its layers are this remote's.
      expect(screen.queryByLabelText('Share layers with')).not.toBeInTheDocument();
      await userEvent.selectOptions(layerList(), 'Activity layer');
      expect(turnedOnBy()).toEqual([
        'A key on this remote, once you set it to “Toggle key layer” in Default',
        'Guide on Harmony Companion',
        'An app or Home Assistant, asking for the activity layer',
      ]);
      // Its named layer is offered, though this map has no keys in it yet.
      await userEvent.selectOptions(layerList(), 'tv');
      expect(screen.queryByRole('button', { name: 'Delete layer' })).not.toBeInTheDocument();
      expect(turnedOnBy()).toEqual([
        'A key on this remote, once you set it to “Toggle key layer” in Default',
        'Red on Harmony Companion, in Watch TV',
        'An app or Home Assistant, using the name tv',
      ]);
      // The call to copy, for this Hub, slot and layer.
      await userEvent.click(screen.getByRole('button', { name: 'How an app turns it on' }));
      const calls = within(screen.getByRole('dialog', { name: 'Turn the layer on from an app' }));
      expect(calls.getByLabelText('Turn it on')).toHaveTextContent(
        'curl -X POST -H "Authorization: Bearer YOUR_TOKEN" "http://192.168.1.1:8089/api/rf/layer?slot=2&on=1&name=tv"',
      );
      expect(calls.getByLabelText('Home Assistant (configuration.yaml)')).toHaveTextContent(
        'rest_command: harmony_layer_tv_on:',
      );
      expect(calls.getByRole('link', { name: 'Make an access token' })).toHaveAttribute(
        'href',
        '#/settings/users',
      );
      await userEvent.click(calls.getByRole('button', { name: 'Close' }));
      await userEvent.click(key(/^Up/));
      await userEvent.selectOptions(sheetOf('Up').getByLabelText('Action'), 'Nothing');
      await userEvent.click(sheetOf('Up').getByRole('button', { name: 'Apply' }));

      await userEvent.type(screen.getByLabelText('New layer'), 'kodi');
      await userEvent.click(screen.getByRole('button', { name: 'Create' }));
      expect(turnedOnBy()).toEqual([
        'A key on this remote, once you set it to “Toggle key layer” in Default',
        'An app or Home Assistant, using the name kodi',
      ]);
      await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
      await waitFor(() => expect(http.post).toHaveBeenCalledTimes(2));
      // The Companion's map first, with the new layer and no keys in it: hub_rf turns on only
      // a layer its map has.
      expect(http.post.mock.calls[0]).toEqual([
        '/api/rf-mapping-save?slot=2',
        { ...companionMap, devices: {}, layers: { ...companionMap.layers, kodi: {} } },
      ]);
      expect(http.post.mock.calls[1]).toEqual([
        '/api/remote-mapping-save',
        {
          ...storedMap,
          layers: { tv: { up: { type: 'none', action: 'none' } }, kodi: {} },
          layerSlot: 2,
        },
      ]);
      expect(hub.map.layerSlot).toBe(2);
    });

    it('shares with the Harmony remote chosen when there are two, the map’s at first', async () => {
      const { http } = setup({
        rf: rfStatusFixture as unknown as RfStatus,
        map: { ...storedMap, layerSlot: 2, layers: { '1001': {} } },
        slotMaps: { 1: { activities: { '1001': {} } }, 2: companionMap },
      });
      await openLayers();
      const share = await screen.findByLabelText('Share layers with');
      expect(share).toHaveValue('2');
      expect(
        within(share)
          .getAllByRole('option')
          .map((option) => option.textContent),
      ).toEqual(['Slot 1 · Harmony Ultimate', 'Slot 2 · Harmony Companion']);
      await userEvent.selectOptions(share, '1');
      await userEvent.selectOptions(layerList(), 'Activity layer');
      await waitFor(() =>
        expect(turnedOnBy()).toEqual([
          'A key on this remote, once you set it to “Toggle key layer” in Default',
          'An app or Home Assistant, asking for the activity layer',
        ]),
      );
      expect(within(layerList()).queryByRole('option', { name: 'tv' })).not.toBeInTheDocument();
      await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
      await waitFor(() => expect(http.post).toHaveBeenCalledTimes(1));
      expect(http.post.mock.calls[0][1]).toEqual({
        ...storedMap,
        layers: { '1001': {} },
        layerSlot: 1,
      });
    });

    it('moves the layers to the Harmony remote paired when the map’s is gone', async () => {
      const { http } = setup({
        rf: oneRemote,
        map: { ...storedMap, layerSlot: 5, layers: { amp: {} } },
        slotMaps: { 2: companionMap },
      });
      await openLayers();
      await userEvent.selectOptions(layerList(), 'amp');
      expect(turnedOnBy()).toEqual([
        'A key on this remote, once you set it to “Toggle key layer” in Default',
        'An app or Home Assistant, using the name amp',
      ]);
      await userEvent.click(key(/^Up/));
      await userEvent.selectOptions(sheetOf('Up').getByLabelText('Action'), 'Nothing');
      await userEvent.click(sheetOf('Up').getByRole('button', { name: 'Apply' }));
      await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
      await waitFor(() => expect(http.post).toHaveBeenCalledTimes(2));
      expect(http.post.mock.calls[0][0]).toBe('/api/rf-mapping-save?slot=2');
      expect(http.post.mock.calls[1][1]).toMatchObject({ layerSlot: 2 });
    });

    it('gives no map to a Harmony remote that has none', async () => {
      const { http } = setup({ rf: oneRemote, map: { ...storedMap, layers: { amp: {} } } });
      await openLayers();
      await userEvent.selectOptions(layerList(), 'amp');
      await userEvent.click(key(/^Up/));
      await userEvent.selectOptions(sheetOf('Up').getByLabelText('Action'), 'Nothing');
      await userEvent.click(sheetOf('Up').getByRole('button', { name: 'Apply' }));
      await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
      await waitFor(() => expect(http.post).toHaveBeenCalledTimes(1));
      expect(http.post.mock.calls[0][0]).toBe('/api/remote-mapping-save');
    });

    it('keeps the slot of a map while hub_rf does not answer, and a toggle it does not change', async () => {
      const gone = {
        action: 'layer_toggle',
        layer: 'gone',
        on: { deviceId: '9999', command: 'Green' },
        off: { deviceId: '2002', command: 'KEY_ENTER', value: 2 },
      };
      const { http } = setup({
        map: { ...storedMap, layerSlot: 5, activities: { '-1': { blue: gone, red: gone } } },
      });
      await openLayers();
      expect(screen.queryByLabelText('Share layers with')).not.toBeInTheDocument();
      await userEvent.selectOptions(screen.getByLabelText('Activity'), '-1');
      await userEvent.click(key(/^Blue/));
      expect(sheetOf('Blue').getByLabelText('Target layer')).toHaveDisplayValue('gone (deleted)');
      await userEvent.click(sheetOf('Blue').getByRole('button', { name: 'Apply' }));
      await userEvent.click(key(/^Red/));
      await userEvent.click(sheetOf('Red').getByRole('button', { name: 'Clear key' }));
      await userEvent.click(screen.getByRole('button', { name: 'Save mappings' }));
      await waitFor(() => expect(http.post).toHaveBeenCalled());
      expect(http.post.mock.calls[0][1]).toEqual({
        ...storedMap,
        layerSlot: 5,
        activities: { '-1': { blue: gone } },
      });
    });
  });

  it('offers Retry when the map cannot be read', async () => {
    setup({}, 'Hub busy');
    expect(await screen.findByText('The key map could not be read: Hub busy')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Auto-map' })).toBeDisabled();
  });
});
