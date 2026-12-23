import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { Device } from '../../../lib/services/types';
import FavoritesImportSheet from './FavoritesImportSheet.svelte';
import { channelSteps } from './favorites-import';

const digits = Array.from({ length: 10 }, (_, d) => ({ name: `Number${d}`, id: `n${d}` }));
const cable: Device = {
  id: '7',
  name: 'Cable Box',
  type: 'IR',
  commands: [
    ...digits,
    { name: 'Enter', id: 'ent' },
    // an earlier import of channel 1, with Enter
    {
      name: 'Channel 1',
      id: 'c1',
      transport: 'macro',
      macroSteps: channelSteps('1', digits, { name: 'Enter', id: 'ent' }),
    },
  ],
};
const lamp: Device = { id: '8', name: 'Lamp', type: 'IR', commands: [{ name: 'PowerOn' }] };

function setup(current = 0) {
  const http = { post: vi.fn(async () => ({ ok: true, commandId: 'new' })) };
  const onimport = vi.fn();
  const onclose = vi.fn();
  render(FavoritesImportSheet, {
    props: { devices: [lamp, cable], deviceId: '8', current, http, onimport, onclose },
  });
  return { http, onimport };
}

beforeEach(() => setLocale('en'));

describe('FavoritesImportSheet', () => {
  it('saves a sequence for each new channel and imports the favourites', async () => {
    const user = userEvent.setup();
    const { http, onimport } = setup(2);
    await user.type(screen.getByLabelText('Channel list'), '1,One{enter}22,Twenty-two{enter}x,No');
    expect(screen.getByText('2 channels to import, 1 skipped.')).toBeInTheDocument();
    expect(screen.getByText('Line 3: no channel number')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Import 2 channels' }));

    // channel 1 exists with the same keys: only 22 is saved, on the device with digits
    expect(http.post).toHaveBeenCalledTimes(1);
    expect(http.post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({
        deviceId: '7',
        name: 'Channel 22',
        transport: 'macro',
        macroSteps: [
          expect.objectContaining({ command: 'Number2' }),
          { type: 'delay', delay: 300 },
          expect.objectContaining({ command: 'Number2' }),
          { type: 'delay', delay: 300 },
          expect.objectContaining({ command: 'Enter' }),
        ],
      }),
    );
    expect(onimport).toHaveBeenCalledWith(
      [
        { label: 'One', deviceId: '7', command: 'Channel 1' },
        { label: 'Twenty-two', deviceId: '7', command: 'Channel 22' },
      ],
      false,
    );
  });

  it('leaves Enter out when turned off and replaces when asked', async () => {
    const user = userEvent.setup();
    const { http, onimport } = setup(1);
    await user.type(screen.getByLabelText('Channel list'), '1,One');
    await user.click(screen.getByRole('switch', { name: 'Send Enter after the number' }));
    await user.click(screen.getByRole('radio', { name: 'Replace the present favourites' }));
    await user.click(screen.getByRole('button', { name: 'Import 1 channel' }));
    // the stored Channel 1 sends Enter: it is saved again without it
    expect(http.post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({
        name: 'Channel 1',
        oldName: 'Channel 1',
        macroSteps: [expect.objectContaining({ command: 'Number1' })],
      }),
    );
    expect(onimport).toHaveBeenCalledWith(expect.any(Array), true);
  });

  it('says so when no device has the digit commands', () => {
    const http = { post: vi.fn() };
    render(FavoritesImportSheet, {
      props: {
        devices: [lamp],
        deviceId: '8',
        current: 0,
        http,
        onimport: vi.fn(),
        onclose: vi.fn(),
      },
    });
    expect(screen.getByText(/No device has the digit commands/)).toBeInTheDocument();
  });

  it('reports a failed save with how far it got', async () => {
    const user = userEvent.setup();
    const { http, onimport } = setup();
    http.post.mockRejectedValueOnce(new Error('offline'));
    await user.type(screen.getByLabelText('Channel list'), '5,Five');
    await user.click(screen.getByRole('button', { name: 'Import 1 channel' }));
    expect(
      await screen.findByText('The import stopped after 0 sequences: offline'),
    ).toBeInTheDocument();
    expect(onimport).not.toHaveBeenCalled();
  });
});
