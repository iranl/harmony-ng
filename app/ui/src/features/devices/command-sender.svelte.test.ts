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

  it('sends a step in place of a value, on the holds and the release too', async () => {
    const { http, sender } = setup();
    for (const action of ['press', 'hold', 'release'] as const) {
      await sender.send(tv, { name: 'Brightness' }, { action, by: -5 });
      const sent = { deviceId: '2001', command: 'Brightness', action, by: -5, live: true };
      expect(http.post.mock.lastCall?.slice(0, 2)).toEqual(['/api/ir-send', sent]);
    }
  });

  it('gives the Hub reason of a command it could not send yet, with Retry', async () => {
    const { http, snackbar, sender } = setup();
    await sender.send(tv, powerOn);
    http.post.mockRejectedValueOnce(
      new HubError('http', 'send queue full', { status: 503, data: { ok: false } }),
    );

    await sender.send(tv, powerOn);

    expect(sender.status).toBe('');
    expect(snackbar.show).toHaveBeenCalledWith('Could not send PowerOn: send queue full', {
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

  it('offers no Retry for a send that failed on the Hub', async () => {
    const { http, snackbar, sender } = setup();
    // 500 also answers a device or command the Hub does not have: a Retry would fail again.
    http.post.mockRejectedValueOnce(new HubError('http', 'IR transmit failed', { status: 500 }));

    await sender.send(tv, powerOn);

    expect(snackbar.show).toHaveBeenCalledWith('Could not send PowerOn: IR transmit failed', {});
  });

  it('keeps the status of the latest press when an earlier one answers last', async () => {
    const { http, sender } = setup();
    let answerFirst: (value: unknown) => void = () => {};
    let failFirst: (error: unknown) => void = () => {};
    http.post.mockReturnValueOnce(new Promise((resolve) => (answerFirst = resolve)));
    http.post.mockReturnValueOnce(new Promise((_, reject) => (failFirst = reject)));

    const first = sender.send(tv, powerOn);
    const second = sender.send(tv, powerOn);
    const third = sender.send(tv, { name: 'PowerOff' });
    await third;
    answerFirst({ ok: true });
    failFirst(new HubError('network', 'Cannot reach the Hub'));
    await Promise.all([first, second]);

    expect(sender.status).toBe('Sent PowerOff to TV');
  });

  it('drops the answer of a press made before the status line was cleared', async () => {
    const { http, sender } = setup();
    let answer: (value: unknown) => void = () => {};
    http.post.mockReturnValueOnce(new Promise((resolve) => (answer = resolve)));

    const press = sender.send(tv, powerOn);
    // Another device opens while the press is on its way.
    sender.clearStatus();
    answer({ ok: true });
    await press;

    expect(sender.status).toBe('');
    // A press after it writes the line again.
    await sender.send(tv, powerOn);
    expect(sender.status).toBe('Sent PowerOn to TV');
  });

  it('says which remote key sent what, and logs each press with its outcome', async () => {
    const { http, sender } = setup();
    http.post.mockResolvedValueOnce({ ok: true });
    http.post.mockRejectedValueOnce(new HubError('http', 'IR transmit failed', { status: 500 }));

    await sender.send(tv, { name: 'Select' }, { label: 'OK' });
    expect(sender.status).toBe('OK → TV · Select');
    await sender.send(tv, { name: 'VolumeUp' }, { action: 'press', label: 'Volume up' });

    expect(sender.log).toEqual([
      expect.objectContaining({
        label: 'Volume up',
        device: 'TV',
        command: 'VolumeUp',
        pending: false,
        error: 'IR transmit failed',
      }),
      expect.objectContaining({ label: 'OK', command: 'Select', pending: false }),
    ]);
    expect(sender.log[1]?.error).toBeUndefined();
  });

  it('sends the holds of a held key quietly, with no log or retry of its press', async () => {
    const { http, snackbar, sender } = setup();
    http.post.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    http.post.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));

    await sender.send(tv, { name: 'VolumeUp' }, { action: 'press', label: 'Volume up' });
    await sender.send(tv, { name: 'VolumeUp' }, { action: 'hold', label: 'Volume up' });
    await sender.send(tv, { name: 'VolumeUp' }, { action: 'release', label: 'Volume up' });

    const calls = http.post.mock.calls as unknown as [string, { action: string }][];
    expect(calls.map(([, body]) => body.action)).toEqual(['press', 'hold', 'release']);
    // The key is let go by now: pressing it again is the way, not a Retry that would hold it.
    expect(snackbar.show).toHaveBeenCalledTimes(1);
    expect(snackbar.show).toHaveBeenCalledWith(
      'Could not send VolumeUp: the Hub did not answer.',
      {},
    );
    expect(sender.log).toHaveLength(1);
  });

  it('sends a release that never left once more, and says when the key may still be down', async () => {
    const { http, snackbar, sender } = setup();
    const unreachable = () => new HubError('network', 'Cannot reach the Hub');
    http.post.mockRejectedValueOnce(unreachable());

    await sender.send(tv, { name: 'DirectionUp' }, { action: 'release', label: 'Up' });

    // The second one went: the key is up, and nothing is said.
    const actions = () =>
      (http.post.mock.calls as unknown as [string, { action: string }][]).map(
        ([, body]) => body.action,
      );
    expect(actions()).toEqual(['release', 'release']);
    expect(snackbar.show).not.toHaveBeenCalled();
    expect(sender.log).toEqual([]);

    http.post.mockRejectedValueOnce(unreachable()).mockRejectedValueOnce(unreachable());
    await sender.send(tv, { name: 'DirectionUp' }, { action: 'release', label: 'Up' });

    expect(actions()).toHaveLength(4);
    expect(snackbar.show).toHaveBeenCalledWith(
      'DirectionUp may still be held down on TV: Cannot reach the Hub',
    );
    expect(sender.log).toEqual([
      expect.objectContaining({
        label: 'Up',
        command: 'DirectionUp',
        error: 'Cannot reach the Hub',
      }),
    ]);

    // A release the Hub refused would be refused again.
    http.post.mockRejectedValueOnce(new HubError('http', 'unknown command', { status: 400 }));
    await sender.send(tv, { name: 'DirectionUp' }, { action: 'release', label: 'Up' });
    expect(actions()).toHaveLength(5);
    expect(sender.log).toHaveLength(2);

    // A session that ended brings the sign-in card, with no message of its own.
    http.post.mockRejectedValueOnce(new HubError('unauthorized', 'Sign in', { status: 401 }));
    await sender.send(tv, { name: 'DirectionUp' }, { action: 'release', label: 'Up' });
    expect(sender.log).toHaveLength(3);
    expect(snackbar.show).toHaveBeenCalledTimes(2);
  });

  it('leaves an ended session to the sign-in card', async () => {
    const { http, snackbar, sender } = setup();
    http.post.mockRejectedValueOnce(new HubError('unauthorized', 'Sign in', { status: 401 }));

    await sender.send(tv, powerOn);

    expect(snackbar.show).not.toHaveBeenCalled();
  });
});
