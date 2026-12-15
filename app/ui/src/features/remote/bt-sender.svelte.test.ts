import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { btAckFixture, btRefusedFixture, btSocket } from '../../test/fixtures/btAck';
import { streamer } from '../../test/fixtures/remote';
import { BtSender } from './bt-sender.svelte';

const host = 'AA:BB:CC:DD:EE:01';

function setup(answer?: Parameters<typeof btSocket>[0]) {
  const ws = btSocket(answer);
  const fallback = {
    status: '',
    send: vi.fn(async (device: Device, command: DeviceCommand) => {
      fallback.status = `${command.name} → ${device.name} (fallback)`;
    }),
  };
  const snackbar = { show: vi.fn() };
  const sender = new BtSender(ws, fallback, snackbar);
  const keys = () => ws.sendAction.mock.calls.map(([, payload]) => payload);
  return { ws, fallback, snackbar, sender, keys };
}

const refused = async (action: string) => btRefusedFixture(action);

describe('BtSender', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('taps a key on the device’s host and says so', async () => {
    const { sender, ws } = setup();

    await sender.send(streamer, { name: 'enter' }, { label: 'Enter' });

    expect(ws.sendAction).toHaveBeenCalledWith('bt_key', {
      key: 'enter',
      keyAction: 'tap',
      target: host,
    });
    expect(sender.status).toBe('Enter → Streaming Box');
  });

  it('sends to the default host for a device with no link', async () => {
    const { sender, keys } = setup();

    await sender.send({ ...streamer, bdaddr: undefined }, { name: 'up' });

    expect(keys()).toEqual([{ key: 'up', keyAction: 'tap' }]);
  });

  it('holds a key down, sends nothing on the beats, and lets it go', async () => {
    const { sender, keys } = setup();

    await sender.send(streamer, { name: 'backspace' }, { action: 'press' });
    await sender.send(streamer, { name: 'backspace' }, { action: 'hold' });
    await sender.send(streamer, { name: 'backspace' }, { action: 'hold' });
    await sender.send(streamer, { name: 'backspace' }, { action: 'release' });

    expect(keys().map((payload) => payload.keyAction)).toEqual(['down', 'up']);
  });

  it('falls back to the device’s saved command when the Hub cannot send the key', async () => {
    const { sender, fallback, snackbar } = setup(refused);

    await sender.send(streamer, { name: 'back' }, { label: 'Back' });

    expect(fallback.send).toHaveBeenCalledWith(streamer, { name: 'Back' }, { label: 'Back' });
    expect(snackbar.show).not.toHaveBeenCalled();
    expect(sender.status).toBe('Back → Streaming Box (fallback)');
  });

  it('falls back when the socket is down too', async () => {
    const { sender, fallback } = setup(() => Promise.reject(new Error('not open')));

    await sender.send(streamer, { name: 'select' }, { action: 'press', label: 'OK' });

    expect(fallback.send).toHaveBeenCalledWith(streamer, { name: 'Select' }, { label: 'OK' });
  });

  it('says why a key with no saved command was not sent', async () => {
    const { sender, fallback, snackbar } = setup(refused);

    await sender.send(streamer, { name: 'f5' }, { label: 'F5' });

    expect(fallback.send).not.toHaveBeenCalled();
    expect(snackbar.show).toHaveBeenCalledWith('F5 not sent: Bluetooth stack not running');
    expect(sender.status).toBe('');
  });

  it('says a held key may still be down when its release fails', async () => {
    let refuse = false;
    const { sender, snackbar } = setup(async (action) =>
      refuse ? btRefusedFixture(action) : btAckFixture(action),
    );

    await sender.send(streamer, { name: 'up' }, { action: 'press', label: 'Up' });
    refuse = true;
    await sender.send(streamer, { name: 'up' }, { action: 'release', label: 'Up' });

    expect(snackbar.show).toHaveBeenCalledWith(
      'Up may still be held down on Streaming Box: Bluetooth stack not running. Release all lets it go.',
    );
  });

  it('lets go quietly a key whose press failed', async () => {
    const { sender, snackbar, keys } = setup(refused);

    await sender.send(streamer, { name: 'f5' }, { action: 'press', label: 'F5' });
    snackbar.show.mockClear();
    await sender.send(streamer, { name: 'f5' }, { action: 'release', label: 'F5' });

    // The release goes anyway: the press may have reached the host after all.
    expect(keys().map((payload) => payload.keyAction)).toEqual(['down', 'up']);
    expect(snackbar.show).not.toHaveBeenCalled();
  });

  it('keeps the status of the latest press when an earlier one answers last', async () => {
    const answers: (() => void)[] = [];
    const { sender } = setup(
      (action) => new Promise((resolve) => answers.push(() => resolve(btAckFixture(action)))),
    );

    const first = sender.send(streamer, { name: 'up' }, { label: 'Up' });
    const second = sender.send(streamer, { name: 'down' }, { label: 'Down' });
    answers[1]();
    await second;
    answers[0]();
    await first;

    expect(sender.status).toBe('Down → Streaming Box');
  });

  it('lets every key go on the host, then a later release is quiet', async () => {
    let refuse = false;
    const { sender, snackbar, keys } = setup(async (action) =>
      refuse ? btRefusedFixture(action) : btAckFixture(action),
    );
    await sender.send(streamer, { name: 'up' }, { action: 'press', label: 'Up' });

    await sender.releaseAll(streamer);

    expect(keys().at(-1)).toEqual({ key: 'release_all', keyAction: 'tap', target: host });
    expect(sender.status).toBe('Every key let go on Streaming Box');
    refuse = true;
    await sender.send(streamer, { name: 'up' }, { action: 'release', label: 'Up' });
    expect(snackbar.show).not.toHaveBeenCalled();
  });

  it('says when Release all fails', async () => {
    const { sender, snackbar } = setup(refused);

    await sender.releaseAll(streamer);

    expect(snackbar.show).toHaveBeenCalledWith(
      'Could not release the keys: Bluetooth stack not running',
    );
  });
});
