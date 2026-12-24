import { describe, expect, it } from 'vitest';
import type { Device } from '../../lib/services/types';
import {
  codeProblem,
  commandFields,
  commandForm,
  formChanged,
  missingPlugin,
  netProblems,
  pluginToSend,
  testPress,
  testProblem,
  typedCodeProblem,
} from './command-form';

const PRONTO = '0000 006D 0000 0002 0010 0020';
const tv: Device = { id: '1', name: 'TV', type: 'IR', commands: [] };

describe('commandForm', () => {
  it('opens a command with its code, protocol, repeats, port and hold behaviour', () => {
    expect(
      commandForm({
        name: 'Mute',
        keyCode: 'G:NEC1:(1)()():3',
        port: 4,
        repeats: 15,
        commandClass: 'repeatable',
      }),
    ).toEqual({
      name: 'Mute',
      protocol: 'keycode',
      code: 'G:NEC1:(1)()():3',
      repeats: 15,
      port: 4,
      commandClass: 'repeatable',
      icon: '',
      httpMethod: 'GET',
      httpPath: '',
      httpBody: '',
      httpContentType: '',
      httpHeaders: '',
      tcpPayload: '',
      tcpFormat: 'text',
    });
  });

  it('gives a command without them the Hub’s defaults', () => {
    expect(commandForm({ name: 'Home', raw: 'HID:0C:0223', port: 256 })).toMatchObject({
      protocol: 'raw',
      repeats: 3,
      port: 0,
      commandClass: 'auto',
    });
    expect(commandForm({ name: 'Jack3', raw: PRONTO, port: 16 }).port).toBe(16);
    expect(commandForm({ name: 'All7', raw: PRONTO, port: 127 }).port).toBe(127);
    expect(commandForm({ name: 'Remote', raw: PRONTO, port: 128 }).port).toBe(128);
  });

  it('populates HTTP and TCP request fields with normalized defaults', () => {
    expect(
      commandForm({
        name: 'PowerOn',
        httpMethod: 'post',
        httpPath: '/api/power',
        httpBody: '{"on":true}',
        httpContentType: 'application/json',
        httpHeaders: [{ name: 'X-Key', value: 'abc' }],
        tcpPayload: 'PWON\\r',
        tcpFormat: 'hex',
      }),
    ).toMatchObject({
      httpMethod: 'POST',
      httpPath: '/api/power',
      httpBody: '{"on":true}',
      httpContentType: 'application/json',
      httpHeaders: 'X-Key: abc',
      tcpPayload: 'PWON\\r',
      tcpFormat: 'hex',
    });
    expect(commandForm({ name: 'Odd', httpMethod: 'TRACE', tcpFormat: 'bin' })).toMatchObject({
      httpMethod: 'GET',
      tcpFormat: 'text',
    });
  });
});

describe('codeProblem', () => {
  const opened = commandForm({ name: 'PowerOn', raw: PRONTO });

  it('keeps a stored code as it is, whatever it holds', () => {
    for (const code of ['HID:07:0052', 'KEY_OK', '']) {
      const stored = commandForm({ name: 'OK', raw: code });
      expect(codeProblem('ir', { ...stored, protocol: 'keycode' }, stored)).toBeNull();
    }
    expect(codeProblem('ir', { ...opened, code: ` ${PRONTO}\n` }, opened)).toBeNull();
  });

  it('needs a new code where the editor shows one', () => {
    expect(codeProblem('bluetooth', { ...opened, code: ' ' }, opened)).toBe(
      'commands.code_required',
    );
    expect(codeProblem('network', { ...opened, code: '' }, opened)).toBeNull();
  });

  it('needs a new infrared code of the protocol picked', () => {
    const keycode = { ...opened, code: 'G:NEC1:(1)()():3' };
    expect(codeProblem('ir', { ...keycode, protocol: 'keycode' }, opened)).toBeNull();
    expect(codeProblem('ir', keycode, opened)).toBe('commands.code_not_raw');
    expect(codeProblem('ir', { ...opened, code: 'HID:07:0028' }, opened)).toBe(
      'commands.code_not_raw',
    );
  });

  it('refuses a new code that plainly belongs to another transport', () => {
    expect(codeProblem('bluetooth', { ...opened, code: `${PRONTO} 0010` }, opened)).toBe(
      'commands.code_not_bluetooth',
    );
    expect(codeProblem('bluetooth', { ...opened, code: 'BLEADV:01' }, opened)).toBeNull();
    expect(codeProblem('plugin', { ...opened, code: 'HID:07:0028' }, opened)).toBe(
      'commands.code_not_plugin',
    );
    expect(codeProblem('plugin', { ...opened, code: 'volume_up' }, opened)).toBeNull();
  });
});

describe('codeProblem where the Hub sends a command by its code', () => {
  it('takes a new code of the other kind: the command changes kind with it', () => {
    const key = commandForm({ name: 'OK', raw: 'HID:07:0052' });
    const mute = commandForm({ name: 'Mute', raw: PRONTO });
    expect(codeProblem('bluetooth', { ...key, code: PRONTO }, key, true)).toBeNull();
    expect(codeProblem('ir', { ...mute, code: 'PS3:16' }, mute, true)).toBeNull();
    expect(codeProblem('ir', { ...mute, code: 'KEY_OK' }, mute, true)).toBe(
      'commands.code_not_raw',
    );
    expect(codeProblem('bluetooth', { ...key, code: PRONTO }, key)).toBe(
      'commands.code_not_bluetooth',
    );
  });
});

describe('testProblem', () => {
  it('says a Bluetooth code goes out once saved only where the Hub sends by the code', () => {
    const mute = commandForm({ name: 'Mute', raw: PRONTO });
    const key = { ...mute, code: 'HID:07:0052' };
    expect(testProblem('ir', key, true)).toBe('commands.test_after_save');
    expect(testProblem('ir', key)).toBe('commands.code_not_raw');
  });
});

describe('formChanged', () => {
  const opened = commandForm({ name: 'Mute', raw: PRONTO, repeats: 3, port: 2 });

  it.each([
    ['name', { name: 'Mute off' }],
    ['code', { code: `${PRONTO} 0030` }],
    ['repeats', { repeats: 4 }],
    ['port', { port: 4 }],
    ['hold behaviour', { commandClass: 'fire_once' as const }],
    ['httpMethod', { httpMethod: 'POST' as const }],
    ['httpPath', { httpPath: '/power' }],
    ['httpBody', { httpBody: '{}' }],
    ['httpContentType', { httpContentType: 'application/json' }],
    ['httpHeaders', { httpHeaders: 'X-Test: 1' }],
    ['tcpPayload', { tcpPayload: 'PWON\\r' }],
    ['tcpFormat', { tcpFormat: 'hex' as const }],
  ])('sees a change of the %s', (_, change) => {
    expect(formChanged({ ...opened, ...change }, opened)).toBe(true);
  });

  it('takes spaces around the name and inside the code, and the protocol, as no change', () => {
    expect(
      formChanged(
        {
          ...opened,
          name: ' Mute ',
          code: ` ${PRONTO.replaceAll(' ', '  ')}\n`,
          protocol: 'keycode',
        },
        opened,
      ),
    ).toBe(false);
  });
});

describe('pluginToSend', () => {
  const device: Device = { id: '9', name: 'Bar', type: 'Combined', plugin: 'beta', commands: [] };
  const ok = { id: 'p1', name: 'Ok', transport: 'plugin', raw: 'PLUGIN:beta:ok' };
  const opened = commandForm(ok);

  it('sends the plugin a new code names', () => {
    const form = { ...opened, code: 'PLUGIN:alpha:ok' };
    expect(pluginToSend(device, ok, 'plugin', form, opened)).toBe('alpha');
  });

  it('else the plugin a command without a field resolves to', () => {
    expect(pluginToSend(device, ok, 'plugin', opened, opened)).toBe('beta');
    expect(pluginToSend(device, { ...ok, plugin: 'beta' }, 'plugin', opened, opened)).toBe(
      undefined,
    );
    expect(pluginToSend(device, ok, 'ir', opened, opened)).toBeUndefined();
  });
});

describe('missingPlugin', () => {
  const ok = commandForm({ name: 'Ok', raw: 'PLUGIN:beta:ok' });
  const bar: Device = {
    id: '9',
    name: 'Bar',
    type: 'Combined',
    plugins: { alpha: {}, beta: {} },
    commands: [],
  };

  it('refuses a new code naming a plugin the combined device does not have, ids exact', () => {
    expect(missingPlugin(bar, 'plugin', { ...ok, code: 'PLUGIN:ALPHA:ok' }, ok)).toBe(
      'commands.plugin_not_on_device',
    );
    expect(missingPlugin(bar, 'plugin', { ...ok, code: 'PLUGIN:alpha:ok' }, ok)).toBeNull();
  });

  it('takes the device’s one plugin when it lists none', () => {
    const one = { ...bar, plugins: {}, plugin: 'beta' };
    expect(missingPlugin(one, 'plugin', { ...ok, code: 'PLUGIN:gamma:ok' }, ok)).toBe(
      'commands.plugin_not_on_device',
    );
  });

  it('refuses any plugin on a combined device that has none', () => {
    const none = { ...bar, plugins: undefined };
    expect(missingPlugin(none, 'plugin', { ...ok, code: 'PLUGIN:alpha:ok' }, ok)).toBe(
      'commands.plugin_not_on_device',
    );
  });

  it('leaves a stored code, an action alone and other devices alone', () => {
    const gamma = { ...ok, code: 'PLUGIN:gamma:ok' };
    expect(missingPlugin(bar, 'plugin', gamma, gamma)).toBeNull();
    expect(missingPlugin(bar, 'plugin', { ...ok, code: 'volume_up' }, ok)).toBeNull();
    expect(missingPlugin({ ...bar, type: 'plugin:beta' }, 'plugin', gamma, ok)).toBeNull();
    expect(missingPlugin(bar, 'ir', gamma, ok)).toBeNull();
  });
});

describe('typedCodeProblem', () => {
  it('checks a code to send, stored or not', () => {
    const stored = commandForm({ name: 'OK', raw: 'KEY_OK' });
    expect(typedCodeProblem('ir', stored)).toBe('commands.code_not_raw');
    expect(typedCodeProblem('ir', { ...stored, code: '' })).toBe('commands.code_required');
    expect(typedCodeProblem('ir', { ...stored, code: PRONTO })).toBeNull();
    expect(typedCodeProblem('network', stored)).toBeNull();
    expect(typedCodeProblem('plugin', { ...stored, code: 'PLUGIN:al.pha:ok' })).toBe(
      'commands.code_plugin_id',
    );
    expect(typedCodeProblem('plugin', { ...stored, code: 'plugin:alpha:ok' })).toBeNull();
    expect(typedCodeProblem('plugin', { ...stored, code: 'plugin:al.pha:ok' })).toBe(
      'commands.code_plugin_id',
    );
  });
});

describe('commandFields', () => {
  const opened = commandForm({ name: ' Home ', raw: ` ${PRONTO}\n`, port: 2, repeats: 5 });

  it('sends the fields of the command’s transport only', () => {
    const form = { ...opened, code: 'G:NEC1:(1)()():3' };
    expect(commandFields('ir', form, opened)).toEqual({
      name: 'Home',
      raw: 'G:NEC1:(1)()():3',
      repeats: 5,
      port: 2,
      commandClass: 'auto',
    });
    expect(commandFields('mqtt', form, opened)).toEqual({ name: 'Home', commandClass: 'auto' });
    expect(commandFields('ha', form, opened)).toEqual({ name: 'Home' });
  });

  it('leaves out a code that did not change, so the Hub keeps it', () => {
    expect(commandFields('bluetooth', opened, opened)).toEqual({
      name: 'Home',
      commandClass: 'auto',
    });
  });

  it('sends the icon only when it changed, and null to remove it', () => {
    const withIcon = commandForm({ name: 'Power', icon: 'power' });
    expect(withIcon.icon).toBe('power');
    expect(commandFields('ha', withIcon, withIcon)).not.toHaveProperty('icon');
    expect(commandFields('ha', { ...withIcon, icon: 'mute' }, withIcon)).toMatchObject({
      icon: 'mute',
    });
    expect(commandFields('ir', { ...withIcon, icon: '' }, withIcon)).toMatchObject({ icon: null });
    expect(commandFields('ir', { ...opened, icon: 'tv' }, opened)).toMatchObject({ icon: 'tv' });
  });

  it('keeps repeats above the legacy editor’s 10', () => {
    const stored = commandForm({ name: 'Mute', raw: PRONTO, repeats: 15 });
    expect(commandFields('ir', stored, stored)).toMatchObject({ repeats: 15 });
  });

  it('includes HTTP or TCP fields when netTransport is given, clearing emptied values', () => {
    const httpOpened = commandForm({
      name: 'Vol',
      httpMethod: 'POST',
      httpPath: '/vol',
      httpBody: '{"v":1}',
      httpContentType: 'application/json',
      httpHeaders: [{ name: 'X-Key', value: '1' }],
    });
    const httpCleared = {
      ...httpOpened,
      httpPath: 'vol2',
      httpBody: '',
      httpContentType: ' ',
      httpHeaders: '',
    };
    expect(commandFields('network', httpCleared, httpOpened, 'http')).toEqual({
      name: 'Vol',
      httpPath: '/vol2',
      httpBody: '',
      httpContentType: '',
      httpHeaders: [],
      commandClass: 'auto',
    });
    const headOpened = commandForm({ name: 'Ping', httpMethod: 'HEAD', httpPath: 'status' });
    expect(headOpened.httpMethod).toBe('HEAD');
    expect(commandFields('network', { ...headOpened, name: 'Check' }, headOpened, 'http')).toEqual({
      name: 'Check',
      commandClass: 'auto',
    });
    expect(
      commandFields('network', { ...headOpened, httpMethod: 'POST' }, headOpened, 'http'),
    ).toEqual({
      name: 'Ping',
      httpMethod: 'POST',
      commandClass: 'auto',
    });
    const tcpForm = commandForm({ name: 'On', tcpPayload: 'A0 B1', tcpFormat: 'hex' });
    expect(commandFields('network', tcpForm, tcpForm, 'tcp')).toEqual({
      name: 'On',
      commandClass: 'auto',
    });
    expect(commandFields('network', { ...tcpForm, tcpPayload: 'A0 B2' }, tcpForm, 'tcp')).toEqual({
      name: 'On',
      tcpPayload: 'A0 B2',
      commandClass: 'auto',
    });
    expect(netProblems(null, httpCleared)).toEqual({});
    expect(netProblems('http', { ...httpOpened, httpPath: '/bad path' })).toHaveProperty('path');
    expect(netProblems('tcp', { ...tcpForm, tcpPayload: 'ZZ' })).toHaveProperty('payload');
  });
});

describe('testPress', () => {
  it('sends on the command’s port, else the device’s, else all for the Hub, keeping 0', () => {
    const form = commandForm({ name: 'Mute', raw: PRONTO });

    expect(testPress({ ...tv, controlPort: 1, pressMinRepeats: 0 }, { ...form, port: 4 })).toEqual({
      port: 4,
      repeats: 0,
    });
    expect(testPress({ ...tv, controlPort: 1 }, form)).toEqual({ port: 1 });
    expect(testPress(tv, form)).toEqual({ port: 7 });
    expect(testPress(tv, form, 7)).toEqual({ port: 127 });
    expect(testPress({ ...tv, controlPort: 0 }, form, 7)).toEqual({ port: 0 });
  });
});
