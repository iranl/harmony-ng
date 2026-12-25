import { describe, expect, it } from 'vitest';
import type { Device, DeviceCommand } from '../../../lib/services/types';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import { addChoices, choiceKey, type TransportChoice } from '../devices';
import {
  addCommandPath,
  catalogueFields,
  catalogueMacro,
  choicePlugin,
  creatableChoices,
  hasCatalogued,
  hasCommand,
  irViewOf,
  nameInSlot,
  namesOfCode,
  needsCommands,
  newCommandFields,
} from './add-command';

const box = inventoryFixture.devices.find(({ id }) => id === '2002')!;
const bt: TransportChoice = { transport: 'bt', label: 'Bluetooth' };
const combined: Device = {
  id: '9',
  name: 'Den',
  type: 'Combined',
  transports: ['ir', 'bt', 'mqtt', 'plugin'],
  plugins: { kodi: {}, lgtv: {} },
  commands: [
    { name: 'Home', transport: 'bt', keyCode: 'HID:0C:0223' },
    { name: 'Menu', transport: 'ir', keyCode: 'HID:0C:0040' },
  ],
};

describe('new commands', () => {
  it('needs them on a device without any, when some can be added here', () => {
    const empty: Device = { id: '10', name: 'TV', type: 'IR', commands: [] };
    expect(needsCommands(empty)).toBe(true);
    expect(needsCommands({ ...combined, commands: [] })).toBe(true);
    expect(needsCommands(combined)).toBe(false);
    // Home Assistant exports its devices' commands itself.
    expect(needsCommands({ ...empty, type: 'HomeAssistant', group: 'cover' })).toBe(false);
  });

  it('addresses the add screen, on one of the infrared creators when named', () => {
    const ir: TransportChoice = { transport: 'ir', label: 'IR' };
    expect(addCommandPath('9', { transport: 'plugin', plugin: 'lgtv', label: '' })).toBe(
      '/devices/9/commands/add/plugin%3Algtv',
    );
    expect(addCommandPath('9', ir, 'paste')).toBe('/devices/9/commands/add/ir/paste');
    expect(irViewOf('paste')).toBe('paste');
    expect(irViewOf('gone')).toBe('learn');
    expect(irViewOf(undefined)).toBe('learn');
  });

  it('offers the transports the screen has creators for, in the device’s order', () => {
    expect(creatableChoices(box)).toEqual([bt]);
    expect(creatableChoices(combined).map(choiceKey)).toEqual([
      'ir',
      'bt',
      'mqtt',
      'plugin:kodi',
      'plugin:lgtv',
    ]);
    expect(creatableChoices({ ...box, type: 'TCP' })).toEqual([{ transport: 'tcp', label: 'TCP' }]);
    // A Home Assistant chip has no creator: Add command opens on the next transport.
    expect(
      creatableChoices({ ...combined, transports: ['ha', 'mqtt'] }).map(
        ({ transport }) => transport,
      ),
    ).toEqual(['mqtt']);
    expect(creatableChoices({ ...box, type: 'MQTT' })).toEqual([
      { transport: 'mqtt', label: 'MQTT' },
    ]);
    expect(creatableChoices(inventoryFixture.devices[0])).toEqual([
      { transport: 'ir', label: 'IR' },
    ]);
    expect(creatableChoices(inventoryFixture.devices.find(({ id }) => id === '2005')!)).toEqual([]);
  });

  it('gives every kind of device its one transport, and Home Assistant none', () => {
    const kind = (type: string, plugin?: string) =>
      addChoices({ id: '1', name: 'D', type, plugin, commands: [] }).map(
        (choice) => choice.transport,
      );
    expect(kind('TCP')).toEqual(['tcp']);
    expect(kind('HTTP')).toEqual(['http']);
    expect(kind('plugin:lgtv', 'lgtv')).toEqual(['plugin']);
    expect(kind('Television')).toEqual(['ir']);
    expect(kind('HomeAssistant')).toEqual([]);
  });

  it('saves a combined device’s command over the transport and plugin picked', () => {
    const command = { name: ' Play ', raw: 'HID:0C:00B0' };
    expect(newCommandFields(box, bt, command)).toEqual({ name: 'Play', raw: 'HID:0C:00B0' });
    expect(newCommandFields(combined, bt, command)).toEqual({
      name: 'Play',
      raw: 'HID:0C:00B0',
      transport: 'bt',
    });
    expect(
      newCommandFields(combined, { transport: 'plugin', plugin: 'lgtv', label: '' }, command),
    ).toMatchObject({ transport: 'plugin', plugin: 'lgtv' });
  });

  it('finds a command already there by name in its slot, or by code', () => {
    expect(hasCommand(box, bt, { name: 'powertoggle', code: 'HID:0C:0030' })).toBe(true);
    expect(hasCommand(box, bt, { name: 'Enter', code: 'hid:key_enter' })).toBe(true);
    expect(hasCommand(box, bt, { name: 'Play', code: 'HID:0C:00B0' })).toBe(false);

    // On a combined device only the slot counts: Menu is an infrared command there.
    expect(hasCommand(combined, bt, { name: 'Home', code: 'HID:0C:9999' })).toBe(true);
    expect(hasCommand(combined, bt, { name: 'Back', code: 'HID:0C:0223' })).toBe(true);
    expect(hasCommand(combined, bt, { name: 'Menu', code: 'HID:0C:0040' })).toBe(false);
    expect(namesOfCode(combined, bt, 'hid:0c:0223')).toEqual(['Home']);
    expect(namesOfCode(combined, bt, 'HID:0C:0040')).toEqual([]);
    expect(nameInSlot(combined, { transport: 'mqtt', label: '' }, 'Home')).toBe(false);
  });

  it('sends a plugin command to the plugin picked, else the device’s', () => {
    const plugin = (choice: Partial<TransportChoice>) =>
      choicePlugin(combined, { transport: 'plugin', label: '', ...choice });
    expect(plugin({ plugin: 'lgtv' })).toBe('lgtv');
    expect(plugin({})).toBe('kodi');
    expect(choicePlugin({ ...box, type: 'plugin:roku-ecp' }, bt)).toBe('roku-ecp');
  });

  it('saves a catalogue entry with its code, range and infrared alternative', () => {
    expect(
      catalogueFields({
        name: 'Volume',
        keyCode: 'PLUGIN:tv:vol',
        raw: 'PLUGIN:tv:vol',
        range: [0, 100],
        irKeyCode: 'G:NEC1:(1)()():3',
        irWhen: 'ir',
      }),
    ).toEqual({
      name: 'Volume',
      raw: 'PLUGIN:tv:vol',
      range: [0, 100],
      irKeyCode: 'G:NEC1:(1)()():3',
      irWhen: 'ir',
    });
    expect(catalogueFields({ name: 'Home', keyCode: 'PLUGIN:tv:home' })).toEqual({
      name: 'Home',
      raw: 'PLUGIN:tv:home',
    });
  });

  it('knows a sequence by its name, and ties its steps to the plugin on a combined device', () => {
    const wake: DeviceCommand = {
      name: 'Wake',
      transport: 'macro',
      macroSteps: [
        { type: 'command', command: 'Check', stopOnError: true },
        { type: 'delay', delay: 500 },
      ],
    };
    const kodi: TransportChoice = { transport: 'plugin', plugin: 'kodi', label: 'kodi' };
    const other: DeviceCommand = { name: 'Other', transport: 'macro', macroSteps: [] };
    const having = (...commands: DeviceCommand[]): Device => ({ ...combined, commands });
    // Neither has a code: that alone does not make them the same.
    expect(hasCatalogued(having(other), kodi, wake)).toBe(false);
    expect(hasCatalogued(having({ ...wake, name: 'wake' }), kodi, wake)).toBe(true);

    expect(catalogueMacro(combined, 'kodi', wake)).toEqual({
      name: 'Wake',
      oldName: '',
      commandId: '',
      commandClass: 'auto',
      steps: [
        {
          type: 'command',
          command: 'Check',
          stopOnError: true,
          transport: 'plugin',
          plugin: 'kodi',
        },
        { type: 'delay', delay: 500 },
      ],
    });
    expect(catalogueMacro({ ...combined, type: 'plugin:kodi' }, 'kodi', wake).steps).toEqual(
      wake.macroSteps,
    );
  });
});
