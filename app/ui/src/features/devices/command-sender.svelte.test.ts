import { describe, expect, it, vi } from 'vitest';
import { HubError } from '../../lib/services/http';
import type { Device } from '../../lib/services/types';
import { inventoryFixture } from '../../test/fixtures/inventory';
import { devicesTab } from '../../test/harness/devices-tab.svelte';

const tv: Device = inventoryFixture.devices[0];
const powerOn = { name: 'PowerOn' };

const setup = () => devicesTab();

describe('CommandSender', () => {
  it('sends to the device and says what went out', async () => {
    const { http, snackbar, sender } = setup();

    await sender.send(tv, powerOn);

    expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
      deviceId: '2001',
      command: 'PowerOn',
      live: true,
    });
    expect(sender.status).toBe('Sent PowerOn to TV');
    expect(snackbar.show).not.toHaveBeenCalled();
  });

  it('gives the Hub reason of a refused command, with Retry', async () => {
    const { http, snackbar, sender } = setup();
    await sender.send(tv, powerOn);
    http.post.mockRejectedValueOnce(
      new HubError('http', 'IR transmit failed', { status: 500, data: { ok: false } }),
    );

    await sender.send(tv, powerOn);

    expect(sender.status).toBe('');
    expect(snackbar.show).toHaveBeenCalledWith('Could not send PowerOn: IR transmit failed', {
      action: { label: 'Retry', onclick: expect.any(Function) },
    });
    const retry = (snackbar.show.mock.calls[0] as unknown[])[1] as {
      action: { onclick: () => void };
    };
    retry.action.onclick();
    await vi.waitFor(() => expect(sender.status).toBe('Sent PowerOn to TV'));
    expect(http.post).toHaveBeenCalledTimes(3);
  });

  it('says the Hub did not answer when it is out of reach', async () => {
    const { http, snackbar, sender } = setup();
    http.post.mockRejectedValueOnce(new HubError('timeout', 'The Hub did not answer'));

    await sender.send(tv, powerOn);

    // The press may have gone out: no Retry, which would toggle a toggle twice.
    expect(snackbar.show).toHaveBeenCalledWith(
      'Could not send PowerOn: the Hub did not answer.',
      {},
    );
  });

  it('offers no Retry for a command the Hub refuses', async () => {
    const { http, snackbar, sender } = setup();
    http.post.mockRejectedValueOnce(
      new HubError('http', "The command's transport is not on the device's list", {
        status: 409,
      }),
    );

    await sender.send(tv, powerOn);

    expect(snackbar.show).toHaveBeenCalledWith(
      "Could not send PowerOn: The command's transport is not on the device's list",
      {},
    );
  });

  it('leaves an ended session to the sign-in card', async () => {
    const { http, snackbar, sender } = setup();
    http.post.mockRejectedValueOnce(new HubError('unauthorized', 'Sign in', { status: 401 }));

    await sender.send(tv, powerOn);

    expect(snackbar.show).not.toHaveBeenCalled();
  });
});
