import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import type { Device, DeviceCommand } from '../../lib/services/types';
import MacroEditor from './MacroEditor.svelte';

// The device of #497's test: one command on each of three transports, and a saved sequence.
const movie: DeviceCommand = {
  id: 'c_7',
  name: 'Movie',
  transport: 'macro',
  commandClass: 'fire_once',
  macroSteps: [
    { type: 'command', command: 'Home', commandId: '2', transport: 'bt', hold: 0 },
    { type: 'delay', delay: 800 },
  ],
};
const livingTv: Device = {
  id: '10',
  name: 'Living TV',
  type: 'Combined',
  transports: ['ir', 'bt', 'http'],
  commands: [
    { id: '1', name: 'PowerOn', transport: 'ir' },
    { id: '2', name: 'Home', transport: 'bt' },
    { id: '3', name: 'Mute', transport: 'http' },
    movie,
  ],
};

function renderEditor(macro: DeviceCommand | null = null) {
  const post = vi.fn(async (): Promise<unknown> => ({ ok: true, commandId: '99' }));
  const props = {
    device: livingTv,
    open: true,
    macro,
    onclose: vi.fn(),
    sender: { send: vi.fn(async () => {}) },
    http: { post } as unknown as Pick<HubHttpClient, 'post'>,
    inventory: { load: vi.fn(async () => {}) },
    snackbar: { show: vi.fn(() => 1) },
  };
  render(MacroEditor, props);
  return { post, ...props };
}

const saved = (post: ReturnType<typeof vi.fn>) =>
  (post.mock.calls.find(([path]) => path === '/api/command-save') as unknown[])[1];

describe('MacroEditor', () => {
  it('creates a sequence across transports, starting from the first command', async () => {
    const { post, onclose, snackbar, inventory } = renderEditor();
    expect(screen.getByRole('dialog', { name: 'New sequence' })).toBeTruthy();

    await userEvent.type(screen.getByLabelText('Command name'), 'TheaterMode');
    await userEvent.click(screen.getByRole('button', { name: 'Add wait' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add command' }));
    await userEvent.selectOptions(screen.getAllByLabelText('Command')[1], '[HTTP] Mute');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(saved(post)).toEqual({
      deviceId: '10',
      name: 'TheaterMode',
      transport: 'macro',
      commandClass: 'auto',
      macroSteps: [
        { type: 'command', command: 'PowerOn', commandId: '1', transport: 'ir' },
        { type: 'delay', delay: 500 },
        { type: 'command', command: 'Mute', commandId: '3', transport: 'http' },
      ],
    });
    expect(onclose).toHaveBeenCalled();
    expect(snackbar.show).toHaveBeenCalledWith('Command saved.');
    expect(inventory.load).toHaveBeenCalled();
  });

  it('offers only commands, never a sequence, as a step', () => {
    renderEditor();

    const options = within(screen.getByLabelText('Command')).getAllByRole('option');
    expect(options.map((option) => option.textContent?.trim())).toEqual([
      '[IR] PowerOn',
      '[BT] Home',
      '[HTTP] Mute',
    ]);
  });

  it('edits a saved sequence: its steps, holds, waits, order and hold behaviour', async () => {
    const { post } = renderEditor(movie);
    expect(screen.getByRole('dialog', { name: 'Edit sequence' })).toBeTruthy();
    expect(screen.getByLabelText('Command')).toHaveValue('1');

    const hold = screen.getByLabelText('Hold (ms)');
    await userEvent.clear(hold);
    await userEvent.type(hold, '1500');
    const wait = screen.getByLabelText('Wait (ms)');
    await userEvent.clear(wait);
    await userEvent.type(wait, '250');
    await userEvent.click(screen.getAllByRole('button', { name: 'Move up' })[1]);
    await userEvent.click(screen.getByRole('radio', { name: /Repeatable/ }));
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(saved(post)).toEqual({
      deviceId: '10',
      name: 'Movie',
      oldName: 'Movie',
      commandId: 'c_7',
      transport: 'macro',
      commandClass: 'repeatable',
      macroSteps: [
        { type: 'delay', delay: 250 },
        { type: 'command', command: 'Home', commandId: '2', transport: 'bt', hold: 1500 },
      ],
    });
  });

  it('keeps stopOnError on a step that gets another command', async () => {
    const { post } = renderEditor({
      ...movie,
      macroSteps: [
        { type: 'command', command: 'Home', commandId: '2', transport: 'bt', stopOnError: true },
      ],
    });

    await userEvent.selectOptions(screen.getByLabelText('Command'), '[HTTP] Mute');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(saved(post)).toMatchObject({
      macroSteps: [
        { type: 'command', command: 'Mute', commandId: '3', transport: 'http', stopOnError: true },
      ],
    });
  });

  it('saves and sends the sequence, and stays open for another try', async () => {
    const { sender, onclose } = renderEditor();
    await userEvent.type(screen.getByLabelText('Command name'), 'TheaterMode');

    await userEvent.click(screen.getByRole('button', { name: 'Save & test' }));

    expect(sender.send).toHaveBeenCalledWith(livingTv, {
      name: 'TheaterMode',
      transport: 'macro',
      id: '99',
    });
    expect(onclose).not.toHaveBeenCalled();
    expect(screen.getByRole('dialog', { name: 'Edit sequence' })).toBeTruthy();
  });

  it('deletes a saved sequence', async () => {
    const { post, snackbar } = renderEditor(movie);

    await userEvent.click(screen.getByRole('button', { name: 'Delete' }));

    expect(post).toHaveBeenCalledWith('/api/command-delete', {
      deviceId: '10',
      command: 'Movie',
      commandId: 'c_7',
      transport: 'macro',
    });
    expect(snackbar.show).toHaveBeenCalledWith('Command deleted.');
  });

  it('asks for a name and a step, and says why the Hub refused a save', async () => {
    const { post } = renderEditor();
    await userEvent.click(screen.getByRole('button', { name: 'Remove step' }));
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));
    expect(await screen.findByText('Enter a command name and add at least one step.')).toBeTruthy();
    expect(post).not.toHaveBeenCalled();

    post.mockRejectedValueOnce(new HubError('http', 'macro steps invalid', { status: 400 }));
    await userEvent.type(screen.getByLabelText('Command name'), 'TheaterMode');
    await userEvent.click(screen.getByRole('button', { name: 'Add wait' }));
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));
    expect(await screen.findByText('macro steps invalid')).toBeTruthy();
  });

  it('stops adding steps at the 32 the Hub takes', async () => {
    renderEditor();
    const addWait = screen.getByRole('button', { name: 'Add wait' });

    for (let i = 1; i < 32; i++) await userEvent.click(addWait);

    expect(addWait).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Add command' })).toBeDisabled();
  });
});
