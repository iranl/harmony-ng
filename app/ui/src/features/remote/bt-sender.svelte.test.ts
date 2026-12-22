import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { BtStatusEvent, Device, DeviceCommand } from '../../lib/services/types';
import { HubWsError } from '../../lib/services/wsRequests';
import { btAckFixture, btRefusedFixture, btSocket } from '../../test/fixtures/btAck';
import { btStatusFixture } from '../../test/fixtures/btStatus';
import { streamer } from '../../test/fixtures/remote';
import { BtSender } from './bt-sender.svelte';

const host = 'AA:BB:CC:DD:EE:01';

function setup(answer?: Parameters<typeof btSocket>[0], status: BtStatusEvent | null = null) {
  const ws = btSocket(answer, status);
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

    expect(fallback.send).toHaveBeenCalledWith(
      streamer,
      { name: 'Back' },
      { action: 'tap', label: 'Back' },
    );
    expect(snackbar.show).not.toHaveBeenCalled();
    expect(sender.status).toBe('Back → Streaming Box (fallback)');
  });

  it.each(['not-open', 'send'] as const)(
    'falls back when the key never left on the socket (%s)',
    async (kind) => {
      const { sender, fallback } = setup(() => Promise.reject(new HubWsError(kind, kind)));

      await sender.send(streamer, { name: 'select' }, { action: 'press', label: 'OK' });

      expect(fallback.send).toHaveBeenCalledWith(
        streamer,
        { name: 'Select' },
        { action: 'press', label: 'OK' },
      );
    },
  );

  it.each(['timeout', 'closed'] as const)(
    'sends nothing more for a key that may have gone out (%s)',
    async (kind) => {
      const { sender, fallback, snackbar } = setup(() =>
        Promise.reject(new HubWsError(kind, kind)),
      );

      await sender.send(streamer, { name: 'play_pause' }, { label: 'Play/pause' });

      // A toggle sent twice would undo itself.
      expect(fallback.send).not.toHaveBeenCalled();
      expect(snackbar.show).toHaveBeenCalledWith(
        'Play/pause may not have reached Streaming Box: no answer from the Hub.',
      );
    },
  );

  it('sends the saved command, and no key, while the host is not connected', async () => {
    const { sender, fallback, ws } = setup(undefined, btStatusFixture);

    await sender.send(streamer, { name: 'play_pause' }, { label: 'Play/pause' });

    expect(ws.sendAction).not.toHaveBeenCalled();
    expect(fallback.send).toHaveBeenCalledWith(
      streamer,
      { name: 'PlayPause' },
      { action: 'tap', label: 'Play/pause' },
    );
    expect(sender.status).toBe('PlayPause → Streaming Box (fallback)');
  });

  it('says that the Hub keeps only the first key for a host that is not connected', async () => {
    const { sender, keys } = setup(undefined, btStatusFixture);

    await sender.send(streamer, { name: 'f5' }, { label: 'F5' });

    expect(keys()).toEqual([{ key: 'f5', keyAction: 'tap', target: host }]);
    expect(sender.status).toBe(
      'F5 → Streaming Box, which is not connected: the Hub connects it again and keeps only the first key',
    );
  });

  it('sends to the Hub’s default host, connected, for a device with no link', async () => {
    const { sender, fallback, keys } = setup(undefined, btStatusFixture);

    await sender.send({ ...streamer, bdaddr: undefined }, { name: 'play_pause' });

    expect(keys()).toEqual([{ key: 'play_pause', keyAction: 'tap' }]);
    expect(fallback.send).not.toHaveBeenCalled();
  });

  it('sends the key to a connected host, though the device has a saved command', async () => {
    const connected = {
      ...btStatusFixture,
      hosts: btStatusFixture.hosts.map((each) => ({ ...each, connected: true })),
    };
    const { sender, fallback, keys } = setup(undefined, connected);

    await sender.send(streamer, { name: 'play_pause' }, { label: 'Play/pause' });

    expect(keys()).toEqual([{ key: 'play_pause', keyAction: 'tap', target: host }]);
    expect(fallback.send).not.toHaveBeenCalled();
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

  it.each(['timeout', 'closed'] as const)(
    'lets go quietly a key whose press may have gone out (%s)',
    async (kind) => {
      const { sender, snackbar, keys } = setup(() => Promise.reject(new HubWsError(kind, kind)));

      await sender.send(streamer, { name: 'f5' }, { action: 'press', label: 'F5' });
      snackbar.show.mockClear();
      await sender.send(streamer, { name: 'f5' }, { action: 'release', label: 'F5' });

      // The press may have reached the host after all.
      expect(keys().map((payload) => payload.keyAction)).toEqual(['down', 'up']);
      expect(snackbar.show).not.toHaveBeenCalled();
    },
  );

  it('sends no release for a key whose press never left', async () => {
    const { sender, keys } = setup(refused);

    await sender.send(streamer, { name: 'f5' }, { action: 'press', label: 'F5' });
    await sender.send(streamer, { name: 'f5' }, { action: 'release', label: 'F5' });

    expect(keys().map((payload) => payload.keyAction)).toEqual(['down']);
  });

  const hold = async (sender: BtSender) => {
    for (const action of ['press', 'hold', 'hold', 'hold', 'release'] as const) {
      await sender.send(streamer, { name: 'up' }, { action, label: 'Up' });
    }
  };
  const holdOnSaved = ['press', 'hold', 'hold', 'hold', 'release'].map((action) => [
    streamer,
    { name: 'DirectionUp' },
    { action, label: 'Up' },
  ]);

  it('holds the saved command, and sends no key, while the host is not connected', async () => {
    const { sender, fallback, ws } = setup(undefined, btStatusFixture);

    await hold(sender);

    expect(fallback.send.mock.calls).toEqual(holdOnSaved);
    expect(ws.sendAction).not.toHaveBeenCalled();
  });

  it('holds the saved command when the Hub refuses the press, and sends no release', async () => {
    const { sender, fallback, keys } = setup(refused);

    await hold(sender);

    expect(fallback.send.mock.calls).toEqual(holdOnSaved);
    expect(keys()).toEqual([{ key: 'up', keyAction: 'down', target: host }]);
  });

  it('taps the saved command for a refused press already let go', async () => {
    const answers: (() => void)[] = [];
    const { sender, fallback, keys } = setup(
      (action) => new Promise((resolve) => answers.push(() => resolve(btRefusedFixture(action)))),
    );

    const press = sender.send(streamer, { name: 'up' }, { action: 'press', label: 'Up' });
    const release = sender.send(streamer, { name: 'up' }, { action: 'release' });
    answers.forEach((answer) => answer());
    await Promise.all([press, release]);

    // The release went while the press was on the way: the key may be down.
    expect(keys().map((payload) => payload.keyAction)).toEqual(['down', 'up']);

    expect(fallback.send).toHaveBeenCalledWith(
      streamer,
      { name: 'DirectionUp' },
      { action: 'tap', label: 'Up' },
    );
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
