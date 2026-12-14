import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import type { Device, DeviceCommand } from '../../lib/services/types';
import CommandEditor from './CommandEditor.svelte';

const PRONTO = '0000 006D 0000 0002 0010 0020';
const powerOn: DeviceCommand = {
  id: 'c_1',
  name: 'PowerOn',
  transport: 'ir',
  keyCode: PRONTO,
  raw: PRONTO,
  port: 0,
  repeats: 3,
};
const home: DeviceCommand = { id: 'c_2', name: 'Home', transport: 'bt', raw: 'HID:0C:0223' };
const connect: DeviceCommand = { id: 'c_3', name: 'Connect', transport: 'bt', raw: 'HID:00:0000' };
const lights: DeviceCommand = { id: 'c_4', name: 'Lights', transport: 'ha' };
const livingTv: Device = {
  id: '10',
  name: 'Living TV',
  type: 'Combined',
  transports: ['ir', 'bt', 'ha'],
  controlPort: 2,
  pressMinRepeats: 1,
  commands: [powerOn, home, connect, lights],
};

function renderEditor(command: DeviceCommand | null = powerOn) {
  const post = vi.fn(async (): Promise<unknown> => ({ ok: true }));
  const props = {
    device: livingTv,
    command,
    onclose: vi.fn(),
    http: { post } as unknown as Pick<HubHttpClient, 'post'>,
    inventory: { load: vi.fn(async () => {}) },
    snackbar: { show: vi.fn(() => 1) },
  };
  const view = render(CommandEditor, props);
  return { post, view, ...props };
}

const dialog = (command: string) => screen.getByRole('dialog', { name: `Edit ${command}` });

describe('CommandEditor', () => {
  it('saves an infrared command with its code, repeats, port and hold behaviour', async () => {
    const { post, onclose, snackbar, inventory } = renderEditor();
    const sheet = within(dialog('PowerOn'));
    expect(sheet.getByRole('radio', { name: 'Raw code' })).toBeChecked();
    expect(sheet.getByLabelText('Infrared code')).toHaveValue(PRONTO);

    await userEvent.clear(sheet.getByLabelText('Command name'));
    await userEvent.type(sheet.getByLabelText('Command name'), 'Power on');
    await userEvent.clear(sheet.getByLabelText('Infrared code'));
    // A Pronto pasted over two lines is saved with single spaces, as the Hub reads it.
    await userEvent.type(
      sheet.getByLabelText('Infrared code'),
      '0000 006D 0000{enter}0002  0010 0020',
    );
    await userEvent.click(sheet.getByRole('button', { name: 'More repeats' }));
    await userEvent.selectOptions(sheet.getByLabelText('Emitter port'), 'Blaster 2');
    await userEvent.click(sheet.getByRole('radio', { name: /Fire once/ }));
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith('/api/command-save', {
      deviceId: '10',
      name: 'Power on',
      raw: PRONTO,
      repeats: 4,
      port: 4,
      commandClass: 'fire_once',
      oldName: 'PowerOn',
      commandId: 'c_1',
      transport: 'ir',
    });
    expect(onclose).toHaveBeenCalled();
    expect(snackbar.show).toHaveBeenCalledWith('Command saved.');
    expect(inventory.load).toHaveBeenCalled();
  });

  it('refuses a code that is not of the protocol picked, and says why until it is', async () => {
    const { post } = renderEditor();
    const sheet = within(dialog('PowerOn'));

    await userEvent.click(sheet.getByRole('radio', { name: 'Keycode' }));
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    const code = sheet.getByLabelText('Infrared code');
    expect(code).toHaveAttribute('aria-invalid', 'true');
    expect(code).toHaveAccessibleDescription('A keycode starts with G: and its protocol.');
    expect(post).not.toHaveBeenCalled();

    await userEvent.clear(code);
    await userEvent.type(code, 'G:NEC1:(1)()():3');
    expect(code).not.toHaveAttribute('aria-invalid');
  });

  it('tests the code as typed, on the device port and with its press repeats', async () => {
    const { post } = renderEditor();
    const sheet = within(dialog('PowerOn'));

    await userEvent.click(sheet.getByRole('button', { name: 'Test' }));

    expect(post).toHaveBeenCalledWith('/api/ir-send', { pronto: PRONTO, port: 2, repeats: 1 });
    expect(await sheet.findByRole('status')).toHaveTextContent('Code sent.');
  });

  it('edits a Bluetooth code and tests the saved command over its transport', async () => {
    const { post } = renderEditor(home);
    const sheet = within(dialog('Home'));
    expect(sheet.queryByRole('radiogroup', { name: 'Protocol' })).toBeNull();
    expect(sheet.queryByLabelText('Emitter port')).toBeNull();
    expect(sheet.getByLabelText('Bluetooth HID code')).toHaveValue('HID:0C:0223');

    await userEvent.click(sheet.getByRole('button', { name: 'Test' }));
    expect(post).toHaveBeenLastCalledWith('/api/ir-send', {
      deviceId: '10',
      command: 'Home',
      commandId: 'c_2',
      transport: 'bt',
      live: true,
    });
    expect(await sheet.findByRole('status')).toHaveTextContent('Sent Home to Living TV');

    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));
    expect(post).toHaveBeenLastCalledWith('/api/command-save', {
      deviceId: '10',
      name: 'Home',
      raw: 'HID:0C:0223',
      commandClass: 'auto',
      oldName: 'Home',
      commandId: 'c_2',
      transport: 'bt',
    });
  });

  it('renames a Home Assistant command without a code or a hold behaviour', async () => {
    const { post } = renderEditor(lights);
    const sheet = within(dialog('Lights'));
    expect(sheet.queryByRole('radiogroup', { name: 'Hold behavior' })).toBeNull();

    await userEvent.type(sheet.getByLabelText('Command name'), ' on');
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith('/api/command-save', {
      deviceId: '10',
      name: 'Lights on',
      oldName: 'Lights',
      commandId: 'c_4',
      transport: 'ha',
    });
  });

  it('deletes a command once confirmed', async () => {
    const { post, onclose, snackbar } = renderEditor(home);

    await userEvent.click(within(dialog('Home')).getByRole('button', { name: 'Delete' }));
    const confirm = screen.getByRole('alertdialog', { name: 'Delete Home?' });
    await userEvent.click(within(confirm).getByRole('button', { name: 'Delete' }));

    expect(post).toHaveBeenCalledWith('/api/command-delete', {
      deviceId: '10',
      command: 'Home',
      commandId: 'c_2',
      transport: 'bt',
    });
    expect(onclose).toHaveBeenCalled();
    expect(snackbar.show).toHaveBeenCalledWith('Command deleted.');
  });

  it('keeps Connect of the Bluetooth link from being deleted', () => {
    renderEditor(connect);
    const sheet = within(dialog('Connect'));

    expect(sheet.queryByRole('button', { name: 'Delete' })).toBeNull();
    expect(sheet.getByText(/they cannot be deleted/)).toBeInTheDocument();
  });

  it('stays open and says why the Hub refused the save', async () => {
    const { post, onclose } = renderEditor();
    post.mockRejectedValueOnce(new HubError('http', 'devices.json is full', { status: 413 }));

    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(await screen.findByText('devices.json is full')).toBeInTheDocument();
    expect(onclose).not.toHaveBeenCalled();
  });

  it('drops the answer to a save made before it opened another command', async () => {
    const { post, view } = renderEditor();
    let refuse: (error: Error) => void = () => {};
    post.mockImplementationOnce(() => new Promise((_, reject) => (refuse = reject)));
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    await view.rerender({ command: home });
    refuse(new HubError('http', 'devices.json is full', { status: 413 }));
    await Promise.resolve();

    expect(within(dialog('Home')).queryByRole('alert')).toBeNull();
    expect(within(dialog('Home')).getByRole('button', { name: 'Save' })).toBeEnabled();
  });

  it('is closed without a command', () => {
    renderEditor(null);

    expect(screen.queryByRole('dialog')).toBeNull();
  });
});
