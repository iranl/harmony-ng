import { cleanup, render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { mockHubHttp } from '../../../test/mock-hub-http';
import type { PluginPairing, PluginPairStatus } from '../../../lib/services/types';
import PairingSheet from './PairingSheet.svelte';

type Get = (path: string) => Promise<unknown>;
type Post = (path: string, body: Record<string, unknown>) => Promise<unknown>;

function renderSheet(
  pairing: PluginPairing,
  replies: PluginPairStatus[],
  extra: {
    initialHost?: string;
    initialPort?: string | number;
    portLabel?: string;
    onpaired?: (config: Record<string, unknown>) => void;
  } = {},
) {
  const http = mockHubHttp<Get, Post>(
    async () => ({}),
    async () => replies.shift() ?? { ok: true, stage: 'waiting' },
  );
  const onclose = vi.fn();
  render(PairingSheet, {
    http,
    open: true,
    pluginId: 'demo-tv',
    name: 'Demo TV',
    pairing,
    onclose,
    pollMs: 1,
    ...extra,
  });
  return http;
}

describe('PairingSheet', () => {
  it('waits for the device to accept the Hub, reading the status', async () => {
    const http = renderSheet({ supported: true, type: 'confirm', timeout_s: 30 }, [
      { ok: true, stage: 'confirm_on_device' },
      { ok: true, stage: 'waiting' },
      { ok: true, stage: 'done', message: 'Accepted on the TV' },
    ]);
    await userEvent.type(screen.getByLabelText('Device address'), '192.0.2.20');
    await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));

    expect(await screen.findByText('Accepted on the TV')).toBeInTheDocument();
    expect(http.post.mock.calls.map((call) => call[1])).toEqual([
      { id: 'demo-tv', action: 'start', host: '192.0.2.20' },
      { id: 'demo-tv', action: 'status' },
      { id: 'demo-tv', action: 'status' },
    ]);
  });

  it('listens without an address and shows what the plugin found', async () => {
    renderSheet({ supported: true, type: 'listen' }, [
      { ok: true, stage: 'listening' },
      { ok: true, stage: 'done', config: { switch_mac: '00:00:5E:00:53:01' } },
    ]);
    expect(screen.queryByLabelText('Device address')).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));

    expect(await screen.findByText('00:00:5E:00:53:01')).toBeInTheDocument();
    expect(screen.getByText('switch_mac')).toBeInTheDocument();
  });

  it('shows the text the plugin sends for scanning as a QR code', async () => {
    renderSheet({ supported: true, type: 'listen' }, [
      { ok: true, stage: 'done', message: 'Pairing code: 1234', qr: 'MT:DEMO' },
    ]);
    expect(screen.queryByRole('img', { name: 'Code' })).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));

    expect(await screen.findByText('Pairing code: 1234')).toBeInTheDocument();
    expect(screen.getByRole('img', { name: 'Code' })).toBeInTheDocument();
  });

  it('stops on the plugin error while it waits', async () => {
    renderSheet({ supported: true, type: 'listen' }, [
      { ok: true, stage: 'listening' },
      { ok: false, stage: 'error', message: 'No device heard' },
    ]);
    await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('Pairing failed: No device heard');
    expect(screen.getByRole('button', { name: 'Start pairing' })).toBeInTheDocument();
  });

  it('starts on the address typed in the device settings and hands back what it learned', async () => {
    const onpaired = vi.fn();
    const http = renderSheet(
      { supported: true, type: 'confirm' },
      [
        { ok: true, stage: 'confirm_on_device' },
        { ok: true, stage: 'done', config: { client_key: 'k-1' } },
      ],
      { initialHost: '192.0.2.30', onpaired },
    );

    expect(screen.getByLabelText('Device address')).toHaveValue('192.0.2.30');
    await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));

    expect(await screen.findByText('k-1')).toBeInTheDocument();
    expect(http.post.mock.calls[0][1]).toMatchObject({ host: '192.0.2.30' });
    expect(onpaired).toHaveBeenCalledWith({ client_key: 'k-1' });
  });

  it('sends a manual port as a number on start and pin requests', async () => {
    const http = renderSheet(
      { supported: true, type: 'pin_display', pin_length: 4 },
      [
        { ok: true, stage: 'pin_required' },
        { ok: true, stage: 'done', message: 'Paired' },
      ],
      { initialHost: '192.0.2.40', initialPort: '49153', portLabel: 'Companion port' },
    );

    expect(screen.getByLabelText('Companion port')).toHaveValue('49153');
    await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));
    await userEvent.type(await screen.findByLabelText('Code'), '1234');
    await userEvent.click(screen.getByRole('button', { name: 'Verify code' }));

    expect(await screen.findByText('Paired')).toBeInTheDocument();
    expect(http.post.mock.calls.map((call) => call[1])).toEqual([
      { id: 'demo-tv', action: 'start', host: '192.0.2.40', port: 49153 },
      { id: 'demo-tv', action: 'pin', host: '192.0.2.40', port: 49153, pin: '1234' },
    ]);
  });

  it('refuses a typed port that is zero, out of range, or not a number', async () => {
    for (const initialPort of ['0', '70000', 'abc']) {
      const http = renderSheet(
        { supported: true, type: 'confirm' },
        [{ ok: true, stage: 'confirm_on_device' }],
        { initialHost: '192.0.2.40', initialPort, portLabel: 'Companion port' },
      );
      await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));
      expect(
        await screen.findByText('Enter a port from 1 to 65535, or leave it empty.'),
      ).toBeInTheDocument();
      expect(http.post).not.toHaveBeenCalled();
      cleanup();
    }
  });

  it('takes a numeric port from the device settings', async () => {
    const http = renderSheet(
      { supported: true, type: 'confirm' },
      [
        { ok: true, stage: 'confirm_on_device' },
        { ok: true, stage: 'done' },
      ],
      { initialHost: '192.0.2.40', initialPort: 49153, portLabel: 'Companion port' },
    );
    await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));
    expect(await screen.findByRole('button', { name: 'Done' })).toBeInTheDocument();
    expect(http.post.mock.calls[0][1]).toEqual({
      id: 'demo-tv',
      action: 'start',
      host: '192.0.2.40',
      port: 49153,
    });
  });

  it('omits port when it is blank, or invalid without a visible port field', async () => {
    for (const [initialPort, portLabel] of [
      ['', 'Companion port'],
      ['70000', undefined],
    ] as const) {
      const http = renderSheet(
        { supported: true, type: 'confirm' },
        [
          { ok: true, stage: 'confirm_on_device' },
          { ok: true, stage: 'done' },
        ],
        { initialHost: '192.0.2.40', initialPort, portLabel },
      );
      await userEvent.click(screen.getByRole('button', { name: 'Start pairing' }));
      expect(await screen.findByRole('button', { name: 'Done' })).toBeInTheDocument();
      expect(http.post.mock.calls[0][1]).toEqual({
        id: 'demo-tv',
        action: 'start',
        host: '192.0.2.40',
      });
      cleanup();
    }
  });
});
