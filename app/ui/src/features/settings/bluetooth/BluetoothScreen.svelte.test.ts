import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { flushSync } from 'svelte';
import { describe, expect, it, vi } from 'vitest';
import type { BtStatus, BtStatusEvent, Device } from '../../../lib/services/types';
import { btStatusFixture, btStatusStoppedFixture } from '../../../test/fixtures/btStatus';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import { mockHubHttp } from '../../../test/mock-hub-http';
import BluetoothScreen from './BluetoothScreen.svelte';

const devices = inventoryFixture.devices as Device[];

const services = {
  ok: true,
  rf_enabled: true,
  rf_running: true,
  bt_enabled: true,
  bt_running: true,
};

function setup(
  status: BtStatus = btStatusFixture,
  post: () => Promise<unknown> = async () => ({ ok: true }),
  btEnabled = true,
) {
  const http = mockHubHttp(
    async (path: string) =>
      path === '/api/services' ? { ...services, bt_enabled: btEnabled } : status,
    post,
  );
  const hub = $state<{ btStatus: BtStatusEvent | null }>({ btStatus: null });
  const inventory = { devices, follow: () => {}, load: vi.fn(async () => {}) };
  const snackbar = { show: vi.fn(() => 0) };
  render(BluetoothScreen, { http, hub, inventory, snackbar });
  const push = (next: Partial<BtStatus>) => {
    hub.btStatus = { ...btStatusFixture, ...next, type: 'bt_status', seq: 30, ts: 2 };
    flushSync();
  };
  return { http, inventory, snackbar, push };
}

const posts = (http: ReturnType<typeof setup>['http']) => http.post.mock.calls;

/** A row of the status list as read aloud: its title, then what it says. */
const row = (title: string) =>
  within(screen.getByRole('list', { name: 'Status' }))
    .getAllByRole('listitem')
    .map((item) => item.textContent?.replace(/\s+/g, ' ').trim())
    .find((text) => text?.startsWith(title));

describe('BluetoothScreen', () => {
  it('shows the stack, the connected host, the keyboard link and the Bluetooth remote', async () => {
    setup();
    const status = screen.getByRole('list', { name: 'Status' });
    await waitFor(() => expect(status).toHaveTextContent('btstack · process 1234'));
    expect(status).toHaveTextContent('Running');
    expect(status).toHaveTextContent('Media Player');
    expect(status).toHaveTextContent('AA:BB:CC:DD:EE:FF');
    expect(within(status).getByRole('link', { name: /Bluetooth remote/ })).toHaveAttribute(
      'href',
      '#/settings/remotes/b25',
    );
    expect(screen.queryByText(/Bluetooth is not running/)).toBeNull();
  });

  it('shows the keyboard link and the Bluetooth remote as the Hub pushes them', async () => {
    const { push } = setup();
    await waitFor(() => expect(row('Keyboard link')).toBe('Keyboard link Connected'));
    expect(row('Bluetooth remote')).toBe('Bluetooth remote 11:22:33:44:55:66 Connected');

    push({
      host: { connected: false, addr: '', name: '', pairing: true },
      remote: { connected: false, addr: '' },
    });
    expect(row('Keyboard link')).toBe('Keyboard link Pairing');
    expect(row('Bluetooth remote')).toBe('Bluetooth remote Homatics B25 Not connected');
  });

  it('reads the state again on Refresh, and says when that fails', async () => {
    const { http, snackbar } = setup();
    const status = screen.getByRole('list', { name: 'Status' });
    await waitFor(() => expect(status).toHaveTextContent('Media Player'));
    http.get.mockResolvedValueOnce({
      ...btStatusFixture,
      host: { connected: false, addr: '', name: '', pairing: false },
    });

    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    await waitFor(() => expect(status).not.toHaveTextContent('Media Player'));
    expect(row('Keyboard link')).toBe('Keyboard link Not connected');

    http.get.mockRejectedValueOnce(new Error('Cannot reach the Hub'));
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith('Bluetooth: Cannot reach the Hub', {
        duration: 8000,
      }),
    );
  });

  it('says when Bluetooth does not run and offers no pairing', async () => {
    setup(btStatusStoppedFixture);
    expect(await screen.findByText(/Bluetooth is not running on the Hub/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Start pairing' })).toBeDisabled();
    expect(screen.getByText(/No host is paired yet/)).toBeInTheDocument();
  });

  it('turns Bluetooth on when it was turned off', async () => {
    const { http } = setup(btStatusStoppedFixture, undefined, false);
    expect(await screen.findByText(/Bluetooth is off on the Hub/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Turn on' }));
    expect(posts(http)).toEqual([['/api/services/bt-toggle', { enable: true }]]);
  });

  it('starts pairing for the chosen device, profile and pages, then stops it', async () => {
    const { http, snackbar, push } = setup();
    await screen.findByText('Television');

    const form = within(screen.getByRole('form', { name: 'Pairing' }));
    await userEvent.click(form.getByRole('button', { name: 'Start pairing' }));
    expect(form.getByText('Choose the device the new host is for.')).toBeInTheDocument();
    expect(posts(http)).toEqual([]);

    await userEvent.selectOptions(form.getByLabelText('Device to link the host to'), '2002');
    const name = form.getByLabelText('Name the host sees');
    await userEvent.clear(name);
    await userEvent.type(name, 'Living room');
    await userEvent.click(form.getByRole('button', { name: 'Mouse' }));
    await userEvent.click(form.getByRole('button', { name: 'Start pairing' }));

    expect(posts(http)).toEqual([
      [
        '/api/bt-pairing',
        {
          enable: true,
          name: 'Living room',
          deviceId: '2002',
          profile: 'keyboard',
          pages: ['keyboard', 'media'],
        },
      ],
    ]);
    expect(snackbar.show).toHaveBeenCalledWith(
      'The Hub shows itself as “Living room” for Media Player.',
    );

    push({ pairing: true });
    expect(screen.getByText(/choose “Living room”/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Stop pairing' }));
    expect(posts(http)[1]).toEqual(['/api/bt-pairing', { enable: false }]);
  });

  it('pairs as a PlayStation 3 without a name or pages', async () => {
    const { http } = setup();
    await screen.findByText('Television');
    await userEvent.selectOptions(screen.getByLabelText('Device to link the host to'), '2001');
    await userEvent.click(screen.getByRole('radio', { name: /PlayStation 3/ }));
    expect(screen.queryByLabelText('Name the host sees')).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));

    expect(posts(http)).toEqual([
      [
        '/api/bt-pairing',
        { enable: true, name: 'Harmony Keyboard', deviceId: '2001', profile: 'ps3' },
      ],
    ]);
  });

  it('disconnects every host', async () => {
    const { http } = setup();
    await userEvent.click(await screen.findByRole('button', { name: 'Disconnect all' }));
    expect(posts(http)).toEqual([['/api/bt-disconnect', {}]]);
  });

  it('asks for the PIN a host waits for, checks it and sends it', async () => {
    const { http, push } = setup();
    await screen.findByText('Television');
    push({
      pin: { state: 'waiting', addr: 'AA:BB:CC:DD:EE:02', name: 'PlayStation 3', reason: null },
    });

    const sheet = screen.getByRole('dialog', { name: 'Pairing code' });
    expect(sheet).toHaveTextContent('Enter the code shown on PlayStation 3');
    const code = within(sheet).getByLabelText('Code');
    await userEvent.type(code, '12a');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Send code' }));
    expect(within(sheet).getByText('Enter the 1 to 16 digits the host shows.')).toBeInTheDocument();
    expect(posts(http)).toEqual([]);

    await userEvent.clear(code);
    await userEvent.type(code, '84 26 31{Enter}');
    expect(posts(http)).toEqual([['/api/bt-pairing-pin', { pin: '842631' }]]);
    await waitFor(() => expect(screen.queryByRole('dialog', { name: 'Pairing code' })).toBeNull());
  });

  it('cancels the held PIN request when the sheet closes', async () => {
    const { http, push } = setup();
    await screen.findByText('Television');
    push({ pin: { state: 'waiting', addr: 'AA:BB:CC:DD:EE:02', name: 'PS3', reason: null } });
    await userEvent.click(screen.getAllByRole('button', { name: 'Cancel' })[0]);
    expect(posts(http)).toEqual([['/api/bt-pairing-pin', { cancel: true }]]);
  });

  it('says when a host refused the code', async () => {
    const { push } = setup();
    await screen.findByText('Television');
    push({
      pin: { state: 'required', addr: 'AA:BB:CC:DD:EE:02', name: 'PS3', reason: 'wrong_pin' },
    });
    expect(await screen.findByText(/PS3 did not accept the code entered/)).toBeInTheDocument();
    expect(screen.queryByRole('dialog', { name: 'Pairing code' })).toBeNull();
  });

  it('connects, disconnects and changes the pages of each host', async () => {
    const { http } = setup();
    const television = await screen.findByRole('list', { name: 'Television' });
    const player = screen.getByRole('list', { name: 'Media Player' });
    expect(television).toHaveTextContent('AA:BB:CC:DD:EE:01 · Paired');
    expect(player).toHaveTextContent('Default');
    // The television paired with media keys only: the other pages need a new pairing.
    expect(within(television).getByRole('button', { name: 'Keyboard' })).toBeDisabled();

    await userEvent.click(within(television).getByRole('button', { name: 'Connect' }));
    await userEvent.click(within(player).getByRole('button', { name: 'Disconnect' }));
    // A connected host gets its new pages at once.
    await userEvent.click(within(player).getByRole('button', { name: 'Mouse' }));

    expect(posts(http)).toEqual([
      ['/api/bt-connect', { bdaddr: 'AA:BB:CC:DD:EE:01' }],
      ['/api/bt-disconnect', { bdaddr: 'AA:BB:CC:DD:EE:FF' }],
      ['/api/bt-connect', { bdaddr: 'AA:BB:CC:DD:EE:FF', pages: ['keyboard', 'media', 'mouse'] }],
    ]);
  });

  it('sends changed pages with the next Connect of a host that is not connected', async () => {
    const status: BtStatus = {
      ...btStatusFixture,
      hosts: [{ ...btStatusFixture.hosts[1], connected: false }],
    };
    const { http } = setup(status);
    const player = await screen.findByRole('list', { name: 'Media Player' });
    await userEvent.click(within(player).getByRole('button', { name: 'Keyboard' }));
    expect(posts(http)).toEqual([]);
    await userEvent.click(within(player).getByRole('button', { name: 'Connect' }));
    expect(posts(http)).toEqual([
      ['/api/bt-connect', { bdaddr: 'AA:BB:CC:DD:EE:FF', pages: ['media'] }],
    ]);
  });

  it('links another device to a host, unlinking the one it had', async () => {
    const { http, inventory } = setup();
    const player = await screen.findByRole('list', { name: 'Media Player' });
    const linked = within(player).getByLabelText('Linked device');
    // The fixture's Bluetooth device is linked to this host.
    expect(linked).toHaveValue('2002');

    await userEvent.selectOptions(linked, '2001');
    await waitFor(() => expect(inventory.load).toHaveBeenCalled());
    expect(posts(http)).toEqual([
      ['/api/bt-link-device', { deviceId: '2001', bdaddr: 'AA:BB:CC:DD:EE:FF' }],
      ['/api/bt-link-device', { deviceId: '2002', bdaddr: '' }],
    ]);
  });

  it('says when the new device is linked but the one it replaces could not be unlinked', async () => {
    let calls = 0;
    const { inventory, snackbar } = setup(btStatusFixture, async () => {
      calls += 1;
      if (calls === 2) throw new Error('Hub busy');
      return { ok: true };
    });
    const player = await screen.findByRole('list', { name: 'Media Player' });

    await userEvent.selectOptions(within(player).getByLabelText('Linked device'), '2001');

    await waitFor(() => expect(inventory.load).toHaveBeenCalled());
    expect(snackbar.show).toHaveBeenCalledWith(
      expect.stringMatching(/is linked to Media Player, but .* still is too: Hub busy/),
      expect.anything(),
    );
  });

  it('forgets a host only once confirmed', async () => {
    const { http, snackbar } = setup();
    const television = await screen.findByRole('list', { name: 'Television' });
    await userEvent.click(within(television).getByRole('button', { name: 'More for Television' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Forget' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Forget Television?' });
    expect(posts(http)).toEqual([]);

    await userEvent.click(within(dialog).getByRole('button', { name: 'Forget' }));
    expect(posts(http)).toEqual([['/api/bt-forget-host', { addr: 'AA:BB:CC:DD:EE:01' }]]);
    await waitFor(() => expect(snackbar.show).toHaveBeenCalledWith('Television forgotten.'));
  });

  it('logs the pushed changes and the failed requests, and clears the log', async () => {
    const { push } = setup(btStatusFixture, async () => {
      throw new Error('hub_btstack is not running');
    });
    await screen.findByText('Television');
    const log = screen.getByRole('log', { name: 'Diagnostics' });
    expect(log).toHaveTextContent('appear here while this page is open');

    push({ pairing: true, hosts: [btStatusFixture.hosts[0]] });
    expect(log).toHaveTextContent('Pairing mode on');
    expect(log).toHaveTextContent('Media Player removed');

    await userEvent.click(screen.getByRole('button', { name: 'Disconnect all' }));
    await waitFor(() => expect(log).toHaveTextContent('Bluetooth: hub_btstack is not running'));

    await userEvent.click(screen.getByRole('button', { name: 'Clear' }));
    expect(log).not.toHaveTextContent('Pairing mode on');
  });

  describe('a pushed status while something is typed or chosen (UI_INVENTORY 19.04)', () => {
    const waiting = {
      pin: { state: 'waiting', addr: 'AA:BB:CC:DD:EE:02', name: 'PS3', reason: null },
    } as const;

    it('keeps the code being typed, and its focus, while the request still waits', async () => {
      const { push } = setup();
      await screen.findByText('Television');
      push(waiting);
      const code = within(screen.getByRole('dialog', { name: 'Pairing code' })).getByLabelText(
        'Code',
      );
      await userEvent.type(code, '84');

      push({ ...waiting, host: { connected: false, addr: '', name: '', pairing: false } });
      push(waiting);

      expect(code).toHaveValue('84');
      expect(code).toHaveFocus();
    });

    it('keeps the pairing name being typed, and its focus', async () => {
      const { push } = setup();
      await screen.findByText('Television');
      const name = screen.getByRole('textbox', { name: 'Name the host sees' });
      await userEvent.clear(name);
      await userEvent.type(name, 'Den');

      push({ hosts: [] });

      expect(name).toHaveValue('Den');
      expect(name).toHaveFocus();
    });

    it('keeps the pages chosen for a host that is not connected, until the Hub changes them', async () => {
      const { http, push } = setup();
      const television = await screen.findByRole('list', { name: 'Television' });
      const unpaired = { ...btStatusFixture.hosts[0]!, paired_pages: undefined };
      push({ hosts: [unpaired, btStatusFixture.hosts[1]!] });
      const keyboard = within(television).getByRole('button', { name: 'Keyboard' });
      await userEvent.click(keyboard);
      expect(keyboard).toHaveAttribute('aria-pressed', 'true');

      // A status that changes something else, and the host's pages as they were.
      push({ hosts: [{ ...unpaired }, { ...btStatusFixture.hosts[1]!, connected: false }] });
      expect(keyboard).toHaveAttribute('aria-pressed', 'true');
      expect(keyboard).toHaveFocus();
      await userEvent.click(within(television).getByRole('button', { name: 'Connect' }));
      expect(posts(http).at(-1)).toEqual([
        '/api/bt-connect',
        { bdaddr: 'AA:BB:CC:DD:EE:01', pages: ['keyboard', 'media'] },
      ]);

      // The Hub stored other pages for the host: the chips show them.
      push({ hosts: [{ ...unpaired, pages: ['mouse'] }] });
      expect(keyboard).toHaveAttribute('aria-pressed', 'false');
      expect(within(television).getByRole('button', { name: 'Mouse' })).toHaveAttribute(
        'aria-pressed',
        'true',
      );
    });
  });
});
