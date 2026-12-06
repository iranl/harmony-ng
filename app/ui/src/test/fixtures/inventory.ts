import type { Inventory } from '../../lib/services/types';

/** `GET /api/inventory`, docs/API.md 3.1: an infrared device and a Bluetooth device. */
export const inventoryFixture = {
  devices: [
    {
      id: '2001',
      name: 'TV',
      manufacturer: 'Example',
      model: 'Panel-1',
      type: 'Television',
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
      commands: [{ name: 'KEY_ENTER', keyCode: 'HID:KEY_ENTER', raw: 'HID:KEY_ENTER' }],
    },
  ],
} satisfies Inventory;
