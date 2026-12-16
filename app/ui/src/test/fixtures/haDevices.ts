import type { Device } from '../../lib/services/types';

/**
 * A `HomeAssistant` device as `GET /api/inventory` gives it (docs/API.md 12.3), with one command
 * of each kind of 12.2 and one of a kind this app does not know, and a Combined device whose `ha`
 * commands point at two of them (3.10).
 */
export const haLightsFixture: Device = {
  id: '21',
  name: 'Living lights',
  type: 'HomeAssistant',
  source: 'ha',
  group: 'light',
  area: 'Living room',
  stateSource: 'ha',
  ha: { key: '3f2a9c41d0b84e6f8a1b2c3d4e5f6071', exported: true },
  commands: [
    {
      name: 'PowerToggle',
      label: 'Toggle',
      transport: 'ha',
      kind: 'switch',
      ha: { key: 'toggle', exported: true },
    },
    {
      name: 'BrightnessUp',
      label: 'Dim +',
      transport: 'ha',
      kind: 'button',
      class: 'step',
      ha: { key: 'bright_up', exported: true },
    },
    {
      name: 'Brightness',
      label: 'Brightness',
      transport: 'ha',
      kind: 'slider',
      ha: { key: 'brightness', exported: true },
    },
    {
      name: 'Scene',
      label: 'Scene',
      transport: 'ha',
      kind: 'select',
      options: ['Relax', 'Read'],
      ha: { key: 'scene', exported: true },
    },
    {
      name: 'Colour',
      label: 'Colour',
      transport: 'ha',
      kind: 'colour',
      ha: { key: 'colour', exported: true },
    },
  ],
};

export const haCombinedFixture: Device = {
  id: '30',
  name: 'Living room',
  type: 'Combined',
  transports: ['ir', 'ha'],
  commands: [
    { name: 'PowerOn', transport: 'ir', keyCode: '0000 006D 0002 0000 0157 00AC 0015 0689' },
    { name: 'Lights', transport: 'ha', ha: { device: '21', key: 'toggle' } },
    { name: 'Dimmer', transport: 'ha', ha: { device: '21', key: 'brightness' } },
  ],
};
