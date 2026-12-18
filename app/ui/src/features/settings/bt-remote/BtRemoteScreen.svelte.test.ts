import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import type { BtRemoteMap, BtRemoteStatus, ButtonEvent, Device } from '../../../lib/services/types';
import { activitiesFixture } from '../../../test/fixtures/activities';
import { inventoryFixture } from '../../../test/fixtures/inventory';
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
}

function setup(start: Partial<Hub> = {}, fail?: string, failPost?: string) {
  const hub: Hub = { status: paired, map: storedMap, ...start };
  const http = mockHubHttp(
    async (path: string) => {
      if (path === '/api/remote-status') return hub.status;
      if (fail) throw new Error(fail);
      return path === '/api/activities' ? activitiesFixture : hub.map;
    },
    async (path: string, body?: unknown) => {
      if (path === failPost) throw new Error('HTTP 500');
      if (path === '/api/remote-mapping-save') hub.map = body as BtRemoteMap;
      return { ok: true };
    },
  );
  const snackbar = { show: vi.fn(() => 0) };
  const events = $state({ lastButton: null as ButtonEvent | null });
  const props = {
    http,
    hub: events,
    inventory: { devices, follow: () => {} },
    snackbar,
    pollMs: 60_000,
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
  within(screen.getByRole('group', { name: 'Keys of the Homatics B25' })).getByRole('button', {
    name,
  });
const otherKey = (name: string | RegExp) =>
  within(screen.getByRole('group', { name: 'Other keys' })).getByRole('button', { name });

describe('BtRemoteScreen', () => {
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

  it('draws the 38 keys, each saying what it does in the activity chosen', async () => {
    setup();
    const keys = within(await screen.findByRole('group', { name: 'Keys of the Homatics B25' }));
    expect(keys.getAllByRole('button')).toHaveLength(38);
    await waitFor(() => expect(key('Power: Turn off')).toBeInTheDocument());
    expect(key('Volume up: not mapped')).toBeInTheDocument();

    await userEvent.selectOptions(screen.getByLabelText('Activity'), '1001');
    expect(key('Power: Turn off, from no activity')).toBeInTheDocument();
    expect(key('Volume up: Other action (passthrough_bt)')).toBeInTheDocument();
  });

  it('lists the keys other remotes have under the picture, and maps one', async () => {
    const { hub } = setup();
    const others = within(await screen.findByRole('group', { name: 'Other keys' }));
    expect(others.getAllByRole('button')).toHaveLength(17);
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

  it('offers Retry when the map cannot be read', async () => {
    setup({}, 'Hub busy');
    expect(await screen.findByText('The key map could not be read: Hub busy')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Auto-map' })).toBeDisabled();
  });
});
