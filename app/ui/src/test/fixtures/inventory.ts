import type { Inventory } from '../../lib/services/types';

/**
 * `GET /api/inventory`, docs/API.md 3.1: an infrared TV, a Bluetooth media player, an infrared
 * projector hidden from the Devices tab whose command is a bare name (as older files store it), a
 * combined receiver with one name on two transports (3.10) and a Home Assistant light (12.3).
 */
export const inventoryFixture = {
  devices: [
    {
      id: '2001',
      name: 'TV',
      manufacturer: 'Example',
      model: 'Panel-1',
      type: 'Television',
      icon: 'tv',
      controlPort: 7,
      interDeviceDelay: 500,
      interKeyDelay: 100,
      holdInterKeyDelay: 200,
      defaultInterDeviceDelay: 500,
      powerOnDelay: 1500,
      isPowerAlwaysOn: false,
      powerOnSequence: [],
      powerOffSequence: [],
      commands: [
        {
          name: 'PowerOn',
          keyCode: '0000 006d 0022 0002 ...',
          raw: '0000 006d ...',
          port: 7,
          repeats: 3,
        },
        {
          name: 'PowerOff',
          keyCode: '0000 006d 0022 0002 ...',
          raw: '0000 006d ...',
          port: 7,
          repeats: 3,
        },
        { name: 'Input HDMI 1', keyCode: '0000 006d ...', raw: '0000 006d ...', repeats: 3 },
      ],
    },
    {
      id: '2002',
      name: 'Media Player',
      manufacturer: 'Example',
      model: 'Stream-1',
      type: 'BT',
      bdaddr: 'AA:BB:CC:DD:EE:FF',
      btAutoReconnect: 1,
      btReconnectDurationSec: 0,
      btReconnectDelaySec: -1,
      commands: [
        { name: 'KEY_ENTER', keyCode: 'HID:KEY_ENTER', raw: 'HID:KEY_ENTER' },
        { name: 'PowerToggle', keyCode: 'HID:KEY_POWER', raw: 'HID:KEY_POWER' },
      ],
    },
    {
      id: '2003',
      name: 'Projector',
      manufacturer: 'Example',
      model: 'Beam-1',
      type: 'Projector',
      controlPort: 1,
      hideInDevicesTab: true,
      commands: ['PowerToggle'],
    },
    {
      id: '2004',
      name: 'Receiver',
      manufacturer: 'Example',
      model: 'AV-1',
      type: 'Combined',
      transports: ['tcp', 'ir'],
      controlPort: 1,
      tcp: { netHost: '192.0.2.10', netPort: 23 },
      commands: [
        { id: 'c_00000001', name: 'Play', transport: 'tcp', tcpPayload: 'PLAY\\r' },
        { id: 'c_00000002', name: 'Play', transport: 'ir', keyCode: '0000 006D ...', port: 2 },
      ],
    },
    {
      id: '2005',
      name: 'Lamp',
      type: 'HomeAssistant',
      group: 'light',
      icon: 'light',
      commands: [{ name: 'Toggle' }],
    },
  ],
} satisfies Inventory;
