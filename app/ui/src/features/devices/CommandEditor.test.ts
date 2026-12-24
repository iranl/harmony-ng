import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { routerContext } from '../../lib/router/context';
import { createRouter } from '../../lib/router/router.svelte';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { btStatusFixture } from '../../test/fixtures/btStatus';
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
// An infrared TV linked to a host: its keyboard keys go over Bluetooth by their code.
const mute: DeviceCommand = { id: 'c_5', name: 'Mute', keyCode: PRONTO, raw: PRONTO };
const ok: DeviceCommand = { id: 'c_6', name: 'OK', keyCode: 'HID:07:0052', raw: 'HID:07:0052' };
const bedroomTv: Device = { id: '11', name: 'Bedroom TV', type: 'IR', commands: [mute, ok] };

function renderEditor(command: DeviceCommand | null = powerOn, device = livingTv) {
  const post = vi.fn<(...args: unknown[]) => Promise<unknown>>(async () => ({ ok: true }));
  const props = {
    device,
    command,
    onclose: vi.fn(),
    http: { post } as unknown as Pick<HubHttpClient, 'post'>,
    inventory: { load: vi.fn(async () => {}) },
    snackbar: { show: vi.fn(() => 1) },
    hub: {
      sendAction: vi.fn(async () => ({ ok: true }) as never),
      btStatus: btStatusFixture as never,
    },
  };
  const router = createRouter();
  const view = render(CommandEditor, { context: routerContext(router), props });
  return { post, view, router, ...props };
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
      '0000 006D 0000{enter}0002  0010 0030',
    );
    await userEvent.click(sheet.getByRole('button', { name: 'More repeats' }));
    await userEvent.selectOptions(sheet.getByLabelText('Emitter port'), 'Blaster 2');
    await userEvent.click(sheet.getByRole('radio', { name: /Fire once/ }));
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith('/api/command-save', {
      deviceId: '10',
      name: 'Power on',
      raw: '0000 006D 0000 0002 0010 0030',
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

    const code = sheet.getByLabelText('Infrared code');
    await userEvent.click(sheet.getByRole('radio', { name: 'Keycode' }));
    await userEvent.type(code, ' 0030');
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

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

  it('says that a code without a repeat part goes out once, and lets it repeat', async () => {
    const onceOnly = '0000 0068 0002 0000 0156 00AB 0015 05DC';
    const { post } = renderEditor({ ...powerOn, keyCode: onceOnly, raw: onceOnly });
    const sheet = within(dialog('PowerOn'));
    const repeats = sheet.getByRole('spinbutton', { name: 'Repeats' });
    expect(repeats).toBeDisabled();
    expect(repeats).toHaveAccessibleDescription(/a press sends it once/);

    await userEvent.click(sheet.getByRole('button', { name: 'Let it repeat' }));

    const repeating = '0000 0068 0000 0002 0156 00AB 0015 05DC';
    expect(sheet.getByLabelText('Infrared code')).toHaveValue(repeating);
    expect(sheet.getByLabelText('Infrared code')).toHaveFocus();
    expect(sheet.queryByRole('button', { name: 'Let it repeat' })).toBeNull();
    expect(repeats).toBeEnabled();
    expect(repeats).toHaveAccessibleDescription(/repeats set on the device/);
    expect(post).not.toHaveBeenCalled();

    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));
    expect(post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ raw: repeating, repeats: 3 }),
    );
  });

  it('only says that a learned code goes out once', () => {
    renderEditor({ ...powerOn, keyCode: '', raw: 'F9470P2328S1194P230S9C40' });
    const sheet = within(dialog('PowerOn'));
    expect(sheet.getByRole('spinbutton', { name: 'Repeats' })).toBeDisabled();
    expect(sheet.queryByRole('button', { name: 'Let it repeat' })).toBeNull();
  });

  it('tests a changed Bluetooth code as typed, before it is saved (issue #725)', async () => {
    const { post, hub } = renderEditor(home);
    const sheet = within(dialog('Home'));
    const code = sheet.getByLabelText('Bluetooth HID code');
    await userEvent.clear(code);
    await userEvent.type(code, 'win+1');
    expect(sheet.queryByText('Test sends the command as it is saved.')).toBeNull();

    await userEvent.click(sheet.getByRole('button', { name: 'Test' }));
    expect(hub.sendAction).toHaveBeenCalledWith('bt_key', { key: 'win+1', keyAction: 'tap' });
    expect(post).not.toHaveBeenCalled();
    expect(await sheet.findByRole('status')).toHaveTextContent('Key sent to the host.');

    // Back to the saved code: the saved command goes out again, over its transport.
    await userEvent.clear(code);
    await userEvent.type(code, 'HID:0C:0223');
    await userEvent.click(sheet.getByRole('button', { name: 'Test' }));
    expect(post).toHaveBeenLastCalledWith(
      '/api/ir-send',
      expect.objectContaining({ commandId: 'c_2' }),
    );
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
      commandClass: 'auto',
      oldName: 'Home',
      commandId: 'c_2',
      transport: 'bt',
    });
  });

  it('edits an infrared device’s keyboard key as Bluetooth and keeps its code', async () => {
    const { post } = renderEditor(ok, bedroomTv);
    const sheet = within(dialog('OK'));
    expect(sheet.getByLabelText('Bluetooth HID code')).toHaveValue('HID:07:0052');
    expect(sheet.queryByLabelText('Emitter port')).toBeNull();

    await userEvent.click(sheet.getByRole('radio', { name: /Fire once/ }));
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith('/api/command-save', {
      deviceId: '11',
      name: 'OK',
      commandClass: 'fire_once',
      oldName: 'OK',
      commandId: 'c_6',
    });
  });

  it('puts Ctrl, Shift, Alt and Win on a Bluetooth keyboard key, and edits them later', async () => {
    const find: DeviceCommand = { id: 'c_9', name: 'Find', transport: 'bt', raw: 'HID:07:0009' };
    const { post } = renderEditor(find, { ...livingTv, commands: [...livingTv.commands, find] });
    const sheet = within(dialog('Find'));
    const code = sheet.getByLabelText('Bluetooth HID code');
    await userEvent.click(sheet.getByRole('button', { name: 'Ctrl' }));
    expect(code).toHaveValue('ctrl+f');
    await userEvent.click(sheet.getByRole('button', { name: 'Shift' }));
    expect(code).toHaveValue('ctrl+shift+f');
    expect(sheet.getByText('Sends Ctrl+Shift+F')).toBeInTheDocument();
    expect(sheet.getByRole('button', { name: 'Shift' })).toHaveAttribute('aria-pressed', 'true');
    await userEvent.click(sheet.getByRole('button', { name: 'Ctrl' }));
    expect(code).toHaveValue('shift+f');
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));
    expect(post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ name: 'Find', raw: 'shift+f' }),
    );
  });

  it('offers no modifiers for a media key, nor where the code’s prefix sends Bluetooth', async () => {
    renderEditor(home);
    const sheet = within(dialog('Home'));
    expect(sheet.getByRole('button', { name: 'Ctrl' })).toBeDisabled();
    expect(sheet.getByText(/This code takes no modifiers/)).toBeInTheDocument();
    renderEditor(ok, bedroomTv);
    expect(within(dialog('OK')).queryByRole('button', { name: 'Ctrl' })).toBeNull();
  });

  it('offers no modifiers for Connect of the Bluetooth link, nor to a host without the keyboard page', async () => {
    const { view } = renderEditor(connect);
    expect(within(dialog('Connect')).queryByRole('button', { name: 'Ctrl' })).toBeNull();
    view.unmount();
    // AA:BB:CC:DD:EE:01 has the media page only (btStatusFixture)
    const find: DeviceCommand = { id: 'c_9', name: 'Find', transport: 'bt', raw: 'HID:07:0009' };
    renderEditor(find, { ...livingTv, bdaddr: 'AA:BB:CC:DD:EE:01', commands: [find] });
    const sheet = within(dialog('Find'));
    expect(sheet.getByRole('button', { name: 'Ctrl' })).toBeDisabled();
    expect(sheet.getByText(/The host has no keyboard page/)).toBeInTheDocument();
  });

  it('saves a command whose name another one already has, when the name is left as it is', async () => {
    const twin: DeviceCommand = { id: 'c_7', name: 'Mute', keyCode: PRONTO, raw: PRONTO };
    const { post } = renderEditor(twin, { ...bedroomTv, commands: [mute, ok, twin] });
    const sheet = within(dialog('Mute'));

    await userEvent.click(sheet.getByRole('radio', { name: /Fire once/ }));
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ name: 'Mute', commandClass: 'fire_once', commandId: 'c_7' }),
    );
  });

  it('checks a stored code before a test sends it', async () => {
    const broken: DeviceCommand = { id: 'c_8', name: 'Input', raw: 'KEY_OK' };
    const { post } = renderEditor(broken, { ...bedroomTv, commands: [broken] });
    const sheet = within(dialog('Input'));

    await userEvent.click(sheet.getByRole('button', { name: 'Test' }));

    expect(sheet.getByLabelText('Infrared code')).toHaveAccessibleDescription(
      'This is not a raw code: use Pronto hex or learned timings.',
    );
    expect(post).not.toHaveBeenCalled();
  });

  it('makes an infrared device’s keyboard key infrared when given an infrared code', async () => {
    const { post } = renderEditor(ok, bedroomTv);
    const sheet = within(dialog('OK'));

    await userEvent.clear(sheet.getByLabelText('Bluetooth HID code'));
    await userEvent.type(sheet.getByLabelText('Bluetooth HID code'), PRONTO);
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ raw: PRONTO }),
    );
  });

  it('keeps the plugin of a plugin command known by its code alone', async () => {
    const select: DeviceCommand = {
      id: 'p7',
      name: 'Ok',
      transport: 'plugin',
      raw: 'PLUGIN:beta:ok',
    };
    const hub: Device = {
      id: '12',
      name: 'Soundbar',
      type: 'Combined',
      transports: ['plugin'],
      plugin: 'alpha',
      commands: [select],
    };
    const { post } = renderEditor(select, hub);
    const sheet = within(dialog('Ok'));

    await userEvent.type(sheet.getByLabelText('Command name'), ' now');
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ name: 'Ok now', transport: 'plugin', plugin: 'beta' }),
    );
  });

  it('sends the plugin a new code names', async () => {
    const select: DeviceCommand = {
      id: 'p7',
      name: 'Ok',
      transport: 'plugin',
      raw: 'PLUGIN:beta:ok',
    };
    const hub: Device = {
      id: '12',
      name: 'Soundbar',
      type: 'Combined',
      transports: ['plugin'],
      plugins: { alpha: {}, beta: {} },
      plugin: 'beta',
      commands: [select],
    };
    const { post } = renderEditor(select, hub);
    const code = within(dialog('Ok')).getByLabelText('Plugin keycode');

    await userEvent.clear(code);
    await userEvent.type(code, 'PLUGIN:alpha:ok');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ raw: 'PLUGIN:alpha:ok', plugin: 'alpha' }),
    );
  });

  describe('a plugin command moved to another plugin by its code', () => {
    const soundbar = (commands: DeviceCommand[]): Device => ({
      id: '13',
      name: 'Soundbar',
      type: 'Combined',
      transports: ['plugin'],
      plugins: { alpha: {}, beta: {} },
      plugin: 'beta',
      commands,
    });
    const ok: DeviceCommand = { id: 'p1', name: 'Ok', transport: 'plugin', raw: 'PLUGIN:beta:ok' };

    async function moveTo(code: string, name?: string) {
      const sheet = within(dialog('Ok'));
      const field = sheet.getByLabelText('Plugin keycode');
      await userEvent.clear(field);
      await userEvent.type(field, code);
      if (name) {
        await userEvent.clear(sheet.getByLabelText('Command name'));
        await userEvent.type(sheet.getByLabelText('Command name'), name);
      }
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      return sheet;
    }

    it('checks its name in the new plugin', async () => {
      const alphaOk = { id: 'p2', name: 'Ok', transport: 'plugin', plugin: 'alpha' };
      const { post } = renderEditor(ok, soundbar([ok, alphaOk]));

      const sheet = await moveTo('PLUGIN:alpha:ok');

      expect(sheet.getByLabelText('Command name')).toHaveAccessibleDescription(
        'Another command of this device has this name.',
      );
      expect(post).not.toHaveBeenCalled();
    });

    it('refuses a code naming a plugin the device does not have', async () => {
      const { post } = renderEditor(ok, soundbar([ok]));

      const sheet = await moveTo('PLUGIN:ALPHA:ok');

      expect(sheet.getByLabelText('Plugin keycode')).toHaveAccessibleDescription(
        'This device has no plugin with that id.',
      );
      expect(post).not.toHaveBeenCalled();
    });

    it('takes a name only the old plugin has', async () => {
      const betaMenu = { id: 'p3', name: 'Menu', transport: 'plugin', plugin: 'beta' };
      const { post } = renderEditor(ok, soundbar([ok, betaMenu]));

      await moveTo('PLUGIN:alpha:menu', 'Menu');

      expect(post).toHaveBeenCalledWith(
        '/api/command-save',
        expect.objectContaining({ name: 'Menu', plugin: 'alpha' }),
      );
    });
  });

  it('refuses on a combined device a name left as it opened that another command of its slot has', async () => {
    const up: DeviceCommand = { id: 'u1', name: 'Up', transport: 'plugin', raw: 'PLUGIN:beta:up2' };
    const betaUp: DeviceCommand = { id: 'u2', name: 'Up', transport: 'plugin', plugin: 'beta' };
    const bar: Device = {
      id: '14',
      name: 'Bar',
      type: 'Combined',
      transports: ['plugin'],
      plugins: { alpha: {}, beta: {} },
      commands: [up, betaUp],
    };
    const { post } = renderEditor(up, bar);
    const sheet = within(dialog('Up'));

    await userEvent.click(sheet.getByRole('radio', { name: /Fire once/ }));
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(sheet.getByLabelText('Command name')).toHaveAccessibleDescription(
      'Another command of this device has this name.',
    );
    expect(post).not.toHaveBeenCalled();
  });

  it('saves one of a pair on a plugin device that is not combined', async () => {
    const ok: DeviceCommand = { id: 'k1', name: 'Ok', raw: 'PLUGIN:alpha:ok' };
    const twin: DeviceCommand = { id: 'k2', name: 'Ok', raw: 'PLUGIN:alpha:ok2' };
    const box: Device = { id: '15', name: 'Box', type: 'plugin:alpha', commands: [ok, twin] };
    const { post } = renderEditor(ok, box);
    const sheet = within(dialog('Ok'));

    await userEvent.clear(sheet.getByLabelText('Plugin keycode'));
    await userEvent.type(sheet.getByLabelText('Plugin keycode'), 'PLUGIN:beta:ok');
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ name: 'Ok', raw: 'PLUGIN:beta:ok' }),
    );
  });

  it('labels port 0 as the device’s port, and the others as the device settings do', () => {
    renderEditor();

    const options = within(within(dialog('PowerOn')).getByLabelText('Emitter port'))
      .getAllByRole('option')
      .map((option) => option.textContent);
    expect(options).toEqual([
      'Default (device setting)',
      'All: Hub and both blasters',
      'Hub only',
      'Blaster 1',
      'Blaster 2',
      'Hub and blaster 1',
      'Hub and blaster 2',
      'Blasters 1 and 2',
    ]);
  });

  it('refuses a name the Hub would leave empty', async () => {
    const { post } = renderEditor(mute, bedroomTv);
    const name = within(dialog('Mute')).getByLabelText('Command name');

    await userEvent.clear(name);
    await userEvent.type(name, '<>');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    expect(name).toHaveAccessibleDescription('Enter a command name.');
    expect(post).not.toHaveBeenCalled();
  });

  it('forgets a refused save when it opens another command', async () => {
    const { view } = renderEditor(mute, bedroomTv);
    await userEvent.clear(within(dialog('Mute')).getByLabelText('Command name'));
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    await view.rerender({ command: ok });
    const name = within(dialog('OK')).getByLabelText('Command name');
    await userEvent.clear(name);
    await userEvent.type(name, 'mute');

    expect(name).not.toHaveAttribute('aria-invalid');
  });

  it('says a Bluetooth code typed in an infrared command goes out once saved', async () => {
    const { post } = renderEditor(mute, bedroomTv);
    const sheet = within(dialog('Mute'));
    const code = sheet.getByLabelText('Infrared code');

    await userEvent.clear(code);
    await userEvent.type(code, 'HID:07:0052');
    await userEvent.click(sheet.getByRole('button', { name: 'Test' }));

    expect(code).toHaveAccessibleDescription(
      'A Bluetooth code goes out over Bluetooth once saved: Test sends infrared only.',
    );
    expect(post).not.toHaveBeenCalled();
  });

  it('keeps showing a name problem from a refused save after a test', async () => {
    const { post } = renderEditor(mute, bedroomTv);
    const sheet = within(dialog('Mute'));
    const name = sheet.getByLabelText('Command name');

    await userEvent.clear(name);
    await userEvent.type(name, 'OK');
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));
    await userEvent.click(sheet.getByRole('button', { name: 'Test' }));

    expect(name).toHaveAccessibleDescription('Another command of this device has this name.');
    expect(post).not.toHaveBeenCalledWith('/api/command-save', expect.anything());
  });

  it('refuses the name of another command of the device', async () => {
    const { post } = renderEditor(mute, bedroomTv);
    const sheet = within(dialog('Mute'));
    const name = sheet.getByLabelText('Command name');

    await userEvent.clear(name);
    await userEvent.type(name, 'ok');
    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

    expect(name).toHaveAccessibleDescription('Another command of this device has this name.');
    expect(post).not.toHaveBeenCalled();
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

  it('keeps Connect of the Bluetooth link from being renamed or deleted', async () => {
    renderEditor(connect);
    const sheet = within(dialog('Connect'));
    const name = sheet.getByLabelText('Command name');

    await userEvent.type(name, 'ion');
    await userEvent.type(sheet.getByLabelText('Bluetooth HID code'), '1');

    expect(name).toHaveValue('Connect');
    expect(sheet.getByLabelText('Bluetooth HID code')).toHaveValue('HID:00:0000');
    expect(sheet.queryByRole('button', { name: 'Delete' })).toBeNull();
    expect(sheet.getByText(/cannot be renamed or deleted/)).toBeInTheDocument();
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
    // The refusal reaches the editor through several awaits: let them all run.
    await new Promise((resolve) => setTimeout(resolve, 0));

    expect(within(dialog('Home')).queryByRole('alert')).toBeNull();
    expect(within(dialog('Home')).getByRole('button', { name: 'Save' })).toBeEnabled();
  });

  it('drops the answer to a test made before it opened another command', async () => {
    const { post, view } = renderEditor();
    let answer: (reply: unknown) => void = () => {};
    post.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    await userEvent.click(screen.getByRole('button', { name: 'Test' }));

    await view.rerender({ command: home });
    answer({ ok: true });
    await new Promise((resolve) => setTimeout(resolve, 0));

    expect(within(dialog('Home')).queryByRole('status')).toBeNull();
  });

  it('holds Push while it has changes, until the save closes it', async () => {
    const { post, router, view, onclose } = renderEditor();
    let answer: (reply: unknown) => void = () => {};
    post.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    const sheet = within(dialog('PowerOn'));
    expect(router.pushHeld).toBe(false);

    await userEvent.click(sheet.getByRole('radio', { name: 'Keycode' }));
    expect(router.pushHeld).toBe(false);
    await userEvent.click(sheet.getByRole('radio', { name: /Fire once/ }));
    expect(router.pushHeld).toBe(true);

    await userEvent.click(sheet.getByRole('button', { name: 'Save' }));
    expect(router.pushHeld).toBe(true);
    answer({ ok: true, commandId: 'c_1' });
    await vi.waitFor(() => expect(onclose).toHaveBeenCalled());
    await view.rerender({ command: null });
    expect(router.pushHeld).toBe(false);
  });

  it('lets the user leave, without asking twice, once a save asked to leave during is done', async () => {
    const { post, router, onclose } = renderEditor();
    let answer: (reply: unknown) => void = () => {};
    post.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    const leave = vi.spyOn(router, 'confirmLeave');
    await userEvent.click(screen.getByRole('radio', { name: /Fire once/ }));
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));

    await router.navigate('/devices');
    expect(router.leavePending).toBe(true);
    answer({ ok: true, commandId: 'c_1' });

    await vi.waitFor(() => expect(onclose).toHaveBeenCalled());
    expect(leave).toHaveBeenCalled();
    expect(router.leavePending).toBe(false);
  });

  it('shows a plugin command’s infrared alternative and tests it', async () => {
    const hdmi: DeviceCommand = {
      id: 'c_5',
      name: 'HDMI 1',
      transport: 'plugin',
      plugin: 'lgtv',
      keyCode: 'PLUGIN:lgtv:hdmi1',
      irKeyCode: 'G:NEC1:(1)()():3',
      irWhen: 'useIr',
    };
    const { post } = renderEditor(hdmi);
    const sheet = within(dialog('HDMI 1'));
    expect(
      sheet.getByText('Infrared alternative: G:NEC1:(1)()():3, sent instead while useIr is on.'),
    ).toBeInTheDocument();

    await userEvent.click(sheet.getByRole('button', { name: 'Test infrared' }));

    expect(post).toHaveBeenCalledWith('/api/ir-send', {
      pronto: 'G:NEC1:(1)()():3',
      port: 2,
      repeats: 1,
    });
  });

  it('is closed without a command', () => {
    renderEditor(null);

    expect(screen.queryByRole('dialog')).toBeNull();
  });

  describe('HTTP and TCP commands', () => {
    const httpCmd: DeviceCommand = {
      id: 'h_1',
      name: 'PowerOn',
      transport: 'http',
      httpMethod: 'POST',
      httpPath: '/api/power',
      httpBody: '{"on":true}',
      httpContentType: 'application/json',
      httpHeaders: [{ name: 'X-Token', value: 'abc' }],
    };
    const tcpCmd: DeviceCommand = {
      id: 't_1',
      name: 'Mute',
      transport: 'tcp',
      tcpPayload: 'MUON\\r',
      tcpFormat: 'text',
    };
    const httpDev: Device = { id: '20', name: 'HTTP Box', type: 'HTTP', commands: [httpCmd] };
    const tcpDev: Device = { id: '21', name: 'TCP AVR', type: 'TCP', commands: [tcpCmd] };
    const comboDev: Device = {
      id: '22',
      name: 'Combo AVR',
      type: 'Combined',
      transports: ['ir', 'http', 'tcp'],
      commands: [httpCmd, tcpCmd],
    };

    it('edits, validates, and saves an HTTP command including clearing headers', async () => {
      const { post, onclose } = renderEditor(httpCmd, httpDev);
      const sheet = within(dialog('PowerOn'));

      expect(sheet.getByLabelText('Method')).toHaveValue('POST');
      expect(sheet.getByLabelText('Path')).toHaveValue('/api/power');
      expect(sheet.getByLabelText('Body')).toHaveValue('{"on":true}');
      expect(sheet.getByLabelText('Content type')).toHaveValue('application/json');
      expect(sheet.getByLabelText('Headers of this command')).toHaveValue('X-Token: abc');

      await userEvent.clear(sheet.getByLabelText('Path'));
      await userEvent.type(sheet.getByLabelText('Path'), '/bad path');
      await userEvent.click(sheet.getByRole('button', { name: 'Save' }));
      expect(sheet.getByLabelText('Path')).toHaveAttribute('aria-invalid', 'true');
      expect(post).not.toHaveBeenCalled();

      await userEvent.clear(sheet.getByLabelText('Path'));
      await userEvent.type(sheet.getByLabelText('Path'), 'api/standby');
      await userEvent.selectOptions(sheet.getByLabelText('Method'), 'PUT');
      await userEvent.clear(sheet.getByLabelText('Body'));
      await userEvent.clear(sheet.getByLabelText('Content type'));
      await userEvent.clear(sheet.getByLabelText('Headers of this command'));
      await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

      expect(post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '20',
        name: 'PowerOn',
        httpMethod: 'PUT',
        httpPath: '/api/standby',
        httpBody: '',
        httpContentType: '',
        httpHeaders: [],
        commandClass: 'auto',
        oldName: 'PowerOn',
        commandId: 'h_1',
        transport: 'http',
      });
      expect(onclose).toHaveBeenCalled();
    });

    it('rejects a bad HTTP header line before saving', async () => {
      const { post } = renderEditor(httpCmd, httpDev);
      const sheet = within(dialog('PowerOn'));
      const headers = sheet.getByLabelText('Headers of this command');

      await userEvent.clear(headers);
      await userEvent.type(headers, 'not-a-header');
      await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

      expect(headers).toHaveAttribute('aria-invalid', 'true');
      expect(post).not.toHaveBeenCalled();
    });

    it('edits, validates hex, and saves a TCP command', async () => {
      const { post, onclose } = renderEditor(tcpCmd, tcpDev);
      const sheet = within(dialog('Mute'));

      expect(sheet.getByLabelText('Data to send')).toHaveValue('MUON\\r');
      expect(sheet.getByLabelText('Format')).toHaveValue('text');

      await userEvent.selectOptions(sheet.getByLabelText('Format'), 'hex');
      await userEvent.clear(sheet.getByLabelText('Data to send'));
      await userEvent.type(sheet.getByLabelText('Data to send'), 'ZZ');
      await userEvent.click(sheet.getByRole('button', { name: 'Save' }));
      expect(sheet.getByLabelText('Data to send')).toHaveAttribute('aria-invalid', 'true');
      expect(post).not.toHaveBeenCalled();

      await userEvent.clear(sheet.getByLabelText('Data to send'));
      await userEvent.type(sheet.getByLabelText('Data to send'), '0A FF');
      await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

      expect(post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '21',
        name: 'Mute',
        tcpPayload: '0A FF',
        tcpFormat: 'hex',
        commandClass: 'auto',
        oldName: 'Mute',
        commandId: 't_1',
        transport: 'tcp',
      });
      expect(onclose).toHaveBeenCalled();
    });

    it('keeps a HEAD command intact when renamed and saves method when changed', async () => {
      const headCmd: DeviceCommand = {
        id: 'h_2',
        name: 'Ping',
        transport: 'http',
        httpMethod: 'HEAD',
        httpPath: 'status',
      };
      const { post } = renderEditor(headCmd, { ...httpDev, commands: [headCmd] });
      const sheet = within(dialog('Ping'));

      expect(sheet.getByLabelText('Method')).toHaveValue('HEAD');
      await userEvent.clear(sheet.getByLabelText('Command name'));
      await userEvent.type(sheet.getByLabelText('Command name'), 'Check');
      await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

      expect(post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '20',
        name: 'Check',
        commandClass: 'auto',
        oldName: 'Ping',
        commandId: 'h_2',
        transport: 'http',
      });
    });

    it('edits HTTP and TCP commands apart on a Combined device', async () => {
      const first = renderEditor(httpCmd, comboDev);
      const httpSheet = within(dialog('PowerOn'));
      expect(httpSheet.getByLabelText('Method')).toHaveValue('POST');
      await userEvent.selectOptions(httpSheet.getByLabelText('Method'), 'HEAD');
      await userEvent.click(httpSheet.getByRole('button', { name: 'Save' }));
      expect(first.post).toHaveBeenCalledWith(
        '/api/command-save',
        expect.objectContaining({ commandId: 'h_1', transport: 'http', httpMethod: 'HEAD' }),
      );
      expect(first.post.mock.calls[0][1]).not.toHaveProperty('httpPath');
      first.view.unmount();

      const second = renderEditor(tcpCmd, comboDev);
      const tcpSheet = within(dialog('Mute'));
      expect(tcpSheet.getByLabelText('Data to send')).toHaveValue('MUON\\r');
      await userEvent.type(tcpSheet.getByLabelText('Data to send'), '!');
      await userEvent.click(tcpSheet.getByRole('button', { name: 'Save' }));
      expect(second.post).toHaveBeenCalledWith(
        '/api/command-save',
        expect.objectContaining({ commandId: 't_1', transport: 'tcp', tcpPayload: 'MUON\\r!' }),
      );
      expect(second.post.mock.calls[0][1]).not.toHaveProperty('tcpFormat');
    });

    it('duplicates a TCP command as a new one, with every field and no old name', async () => {
      const { post, onclose } = renderEditor(tcpCmd, comboDev);
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      const sheet = within(screen.getByRole('dialog', { name: 'Add a command' }));
      const name = sheet.getByLabelText('Command name');

      expect(name).toHaveValue('Mute (copy)');
      expect(name).toHaveFocus();
      expect(sheet.queryByRole('button', { name: 'Test' })).toBeNull();
      expect(sheet.queryByRole('button', { name: 'Delete' })).toBeNull();

      await userEvent.clear(name);
      await userEvent.type(name, 'mute');
      await userEvent.click(sheet.getByRole('button', { name: 'Save' }));
      expect(name).toHaveAttribute('aria-invalid', 'true');
      expect(post).not.toHaveBeenCalled();

      await userEvent.clear(name);
      await userEvent.type(name, 'Unmute');
      await userEvent.clear(sheet.getByLabelText('Data to send'));
      await userEvent.type(sheet.getByLabelText('Data to send'), 'MUOFF\\r');
      await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

      expect(post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '22',
        name: 'Unmute',
        transport: 'tcp',
        tcpPayload: 'MUOFF\\r',
        tcpFormat: 'text',
        commandClass: 'auto',
      });
      expect(onclose).toHaveBeenCalled();
    });

    it('duplicates an HTTP command with its unchanged request', async () => {
      const { post } = renderEditor(httpCmd, httpDev);
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));

      expect(post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '20',
        name: 'PowerOn (copy)',
        transport: 'http',
        httpMethod: 'POST',
        httpPath: '/api/power',
        httpBody: '{"on":true}',
        httpContentType: 'application/json',
        httpHeaders: [{ name: 'X-Token', value: 'abc' }],
        commandClass: 'auto',
      });
    });
  });

  describe('Duplicate', () => {
    it('makes a new infrared command with the code, repeats and port', async () => {
      const { post } = renderEditor();
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));

      expect(post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '10',
        name: 'PowerOn (copy)',
        transport: 'ir',
        raw: PRONTO,
        repeats: 3,
        port: 0,
        commandClass: 'auto',
      });
    });

    it('keeps the range and infrared alternative of a plugin command for its own action only', async () => {
      const volume: DeviceCommand = {
        id: 'p_1',
        name: 'Volume',
        keyCode: 'PLUGIN:lgtv:volume',
        raw: 'PLUGIN:lgtv:volume',
        range: [0, 100],
        irKeyCode: 'G:NEC1:(1)()():3',
        irWhen: 'useIr',
        port: 2,
        repeats: 5,
      };
      const tv: Device = {
        id: '30',
        name: 'TV',
        type: 'plugin:lgtv',
        plugin: 'lgtv',
        commands: [volume],
      };
      const same = renderEditor(volume, tv);
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(same.post).toHaveBeenCalledWith(
        '/api/command-save',
        expect.objectContaining({
          range: [0, 100],
          irKeyCode: 'G:NEC1:(1)()():3',
          irWhen: 'useIr',
          port: 2,
          repeats: 5,
          plugin: 'lgtv',
        }),
      );
      same.view.unmount();

      const other = renderEditor(volume, tv);
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      const code = screen.getByLabelText('Plugin keycode');
      await userEvent.clear(code);
      await userEvent.type(code, 'PLUGIN:lgtv:files');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      const body = other.post.mock.calls[0][1];
      expect(body).toMatchObject({ raw: 'PLUGIN:lgtv:files', plugin: 'lgtv' });
      expect(body).not.toHaveProperty('range');
      expect(body).not.toHaveProperty('irKeyCode');
      expect(body).not.toHaveProperty('port');
    });

    it('makes a new Bluetooth script with its script, which the Hub marks as one', async () => {
      const login: DeviceCommand = {
        id: 'c_7',
        name: 'Login',
        transport: 'bt',
        raw: 'BT:SCRIPT:TEXT  me\nKEY enter',
        isMacro: true,
      };
      const kept = renderEditor(login, { ...livingTv, commands: [login] });
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      // Unchanged, it goes out as stored, with its lines and spaces.
      expect(kept.post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '10',
        name: 'Login (copy)',
        transport: 'bt',
        script: 'TEXT  me\nKEY enter',
        commandClass: 'auto',
      });
      kept.view.unmount();

      const keyboard: Device = { id: '12', name: 'PC', type: 'Bluetooth', commands: [login] };
      const plain: DeviceCommand = { ...login, transport: undefined };
      const changed = renderEditor(plain, { ...keyboard, commands: [plain] });
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      const code = screen.getByLabelText('Bluetooth HID code');
      await userEvent.clear(code);
      await userEvent.type(code, 'BT:SCRIPT:TEXT you');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(changed.post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '12',
        name: 'Login (copy)',
        script: 'TEXT you',
        commandClass: 'auto',
      });
    });

    it('is an edit again once closed and opened again', async () => {
      const { post, view } = renderEditor();
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await view.rerender({ command: null });
      await view.rerender({ command: powerOn });
      const sheet = within(dialog('PowerOn'));
      expect(sheet.getByLabelText('Command name')).toHaveValue('PowerOn');
      await userEvent.click(sheet.getByRole('button', { name: 'Save' }));

      expect(post).toHaveBeenCalledWith(
        '/api/command-save',
        expect.objectContaining({ name: 'PowerOn', oldName: 'PowerOn', commandId: 'c_1' }),
      );
    });

    it('starts with the name and code typed so far', async () => {
      const { post } = renderEditor();
      const name = screen.getByLabelText('Command name');
      await userEvent.clear(name);
      await userEvent.type(name, 'Power');
      const code = screen.getByLabelText('Infrared code');
      await userEvent.clear(code);
      await userEvent.type(code, '0000 006D 0000 0002 0010 0030');
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      expect(screen.getByLabelText('Command name')).toHaveValue('Power (copy)');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));

      expect(post).toHaveBeenCalledWith(
        '/api/command-save',
        expect.objectContaining({ name: 'Power (copy)', raw: '0000 006D 0000 0002 0010 0030' }),
      );
    });

    it('refuses a copy without a code, cleared or never there', async () => {
      const refused = async (post: unknown) => {
        await userEvent.click(screen.getByRole('button', { name: 'Save' }));
        expect(screen.getByLabelText('Infrared code')).toHaveAccessibleDescription(
          'Enter the command’s code.',
        );
        expect(post).not.toHaveBeenCalled();
      };
      const cleared = renderEditor();
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await userEvent.clear(screen.getByLabelText('Infrared code'));
      await refused(cleared.post);
      cleared.view.unmount();

      // An edit keeps a stored command without a code; a copy of one has nothing to send.
      const empty: DeviceCommand = { id: 'c_8', name: 'Empty', transport: 'ir' };
      const { post } = renderEditor(empty, { ...livingTv, commands: [empty] });
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await refused(post);
    });

    it('tests a copy of an infrared or a Bluetooth command', async () => {
      const infrared = renderEditor();
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await userEvent.click(screen.getByRole('button', { name: 'Test' }));
      expect(infrared.post).toHaveBeenCalledWith(
        '/api/ir-send',
        expect.objectContaining({ pronto: PRONTO }),
      );
      infrared.view.unmount();

      const { hub, post } = renderEditor(home);
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await userEvent.click(screen.getByRole('button', { name: 'Test' }));
      expect(post).toHaveBeenCalledWith(
        '/api/ir-send',
        expect.objectContaining({ commandId: 'c_2' }),
      );
      const code = screen.getByLabelText('Bluetooth HID code');
      await userEvent.clear(code);
      await userEvent.type(code, 'win+1');
      await userEvent.click(screen.getByRole('button', { name: 'Test' }));
      expect(hub.sendAction).toHaveBeenCalledWith('bt_key', { key: 'win+1', keyAction: 'tap' });
    });

    it('says nothing of a Test on a copy the Hub can only send once saved', async () => {
      const commands: DeviceCommand[] = [
        { id: 'n_1', name: 'Files', transport: 'plugin', plugin: 'lgtv', raw: 'PLUGIN:lgtv:files' },
        { id: 'n_2', name: 'On', transport: 'http', httpMethod: 'GET', httpPath: '/on' },
        { id: 'n_3', name: 'Off', transport: 'tcp', tcpPayload: 'OFF', tcpFormat: 'text' },
      ];
      const device: Device = {
        id: '31',
        name: 'Combo',
        type: 'Combined',
        transports: ['plugin', 'http', 'tcp'],
        plugins: { lgtv: {} },
        commands,
      };
      for (const command of commands) {
        const { view } = renderEditor(command, device);
        expect(screen.getByText('Test sends the command as it is saved.')).toBeInTheDocument();
        await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
        expect(screen.queryByText('Test sends the command as it is saved.')).toBeNull();
        expect(screen.queryByRole('button', { name: 'Test' })).toBeNull();
        view.unmount();
      }
    });

    it('sends an unchanged code as it is stored, with its extra spaces', async () => {
      const spaced: DeviceCommand = { ...powerOn, raw: PRONTO.replace(' ', '  ') };
      const { post } = renderEditor(spaced, { ...livingTv, commands: [spaced] });
      await userEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(post).toHaveBeenCalledWith(
        '/api/command-save',
        expect.objectContaining({ raw: '0000  006D 0000 0002 0010 0020' }),
      );
    });

    it('is not offered for Connect of the Bluetooth link', () => {
      renderEditor(connect);
      expect(screen.queryByRole('button', { name: 'Duplicate' })).toBeNull();
    });

    it('is not offered for a Home Assistant command', () => {
      renderEditor(lights);
      expect(screen.queryByRole('button', { name: 'Duplicate' })).toBeNull();
    });
  });
});
