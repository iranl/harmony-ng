import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { BtAdaptersInfo } from '../../../lib/services/types';
import { mockHubHttp } from '../../../test/mock-hub-http';
import BtAdaptersSection from './BtAdaptersSection.svelte';

const internal = {
  hci: 'hci0',
  addr: '00:1A:7D:00:00:01',
  bus: 'uart',
  up: true,
  adapter: 'default',
};
const dongle = { hci: 'hci1', addr: '00:1B:DC:00:00:02', bus: 'usb', up: false, adapter: null };

const single: BtAdaptersInfo = {
  ok: true,
  multi: false,
  configured: false,
  adapters: [
    {
      id: 'default',
      hci: 'hci0',
      roles: ['ble_remote', 'hid_host', 'page', 'adv'],
      running: true,
      manufacturer: 10,
    },
  ],
  roles: { ble_remote: 'default', hid_host: 'default', page: 'default', adv: 'default' },
  present: [internal],
};

function setup(info: BtAdaptersInfo) {
  const post = vi.fn(async () => ({ ok: true }));
  const http = mockHubHttp(async () => info, post);
  const snackbar = { show: vi.fn(() => 0) };
  render(BtAdaptersSection, { http, snackbar });
  return { http, post, snackbar };
}

describe('BtAdaptersSection', () => {
  it('stays hidden with one adapter', async () => {
    const { http } = setup(single);
    await waitFor(() => expect(http.get).toHaveBeenCalledWith('/api/bt/adapters'));
    expect(screen.queryByRole('heading', { name: 'Bluetooth adapters' })).toBeNull();
  });

  it('stays hidden on a Hub that answers something else', async () => {
    const { http } = setup({ ok: true, running: true } as unknown as BtAdaptersInfo);
    await waitFor(() => expect(http.get).toHaveBeenCalled());
    expect(screen.queryByRole('heading', { name: 'Bluetooth adapters' })).toBeNull();
  });

  it('adds a plugged-in dongle, gives it jobs and saves', async () => {
    const { post, snackbar } = setup({ ...single, present: [internal, dongle] });
    await screen.findByRole('heading', { name: 'Bluetooth adapters' });
    const save = screen.getByRole('button', { name: 'Save adapters' });
    expect(save).toBeDisabled();

    await userEvent.click(screen.getByRole('button', { name: 'Add' }));
    expect(screen.queryByRole('button', { name: 'Add' })).toBeNull();
    await userEvent.selectOptions(screen.getByLabelText('Keyboard and mouse for hosts'), 'usb1');
    await userEvent.selectOptions(screen.getByLabelText('Console wake'), 'usb1');
    await userEvent.click(save);

    await waitFor(() =>
      expect(post).toHaveBeenCalledWith('/api/bt/adapters', {
        adapters: [
          { id: 'default', hci: 'hci0' },
          { id: 'usb1', addr: '00:1B:DC:00:00:02' },
        ],
        roles: { ble_remote: 'default', hid_host: 'usb1', page: 'usb1', adv: 'default' },
      }),
    );
    expect(snackbar.show).toHaveBeenCalledWith('Adapters saved: Bluetooth restarts.');
  });

  it('removes an adapter and gives its jobs back to the built-in one', async () => {
    const two: BtAdaptersInfo = {
      ...single,
      multi: true,
      configured: true,
      adapters: [
        { ...single.adapters[0]!, roles: ['ble_remote', 'adv'] },
        {
          id: 'usb1',
          addr: dongle.addr,
          label: 'Dongle',
          roles: ['hid_host', 'page'],
          running: true,
        },
      ],
      roles: { ble_remote: 'default', hid_host: 'usb1', page: 'usb1', adv: 'default' },
      present: [internal, { ...dongle, adapter: 'usb1' }],
    };
    const { post } = setup(two);
    await screen.findByRole('heading', { name: 'Bluetooth adapters' });
    expect(screen.getByLabelText('Console wake')).toHaveValue('usb1');

    await userEvent.click(screen.getByRole('button', { name: 'Remove' }));
    expect(screen.getByLabelText('Console wake')).toHaveValue('default');
    await userEvent.click(screen.getByRole('button', { name: 'Save adapters' }));
    await waitFor(() =>
      expect(post).toHaveBeenCalledWith('/api/bt/adapters', {
        adapters: [{ id: 'default', hci: 'hci0' }],
        roles: { ble_remote: 'default', hid_host: 'default', page: 'default', adv: 'default' },
      }),
    );
  });
});
