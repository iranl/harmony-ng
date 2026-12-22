import { describe, expect, it } from 'vitest';
import type { DeviceUser } from '../../../lib/services/types';
import { usageLines } from './device-users';

describe('usageLines', () => {
  it('says what uses the device, each with the page that removes the use', () => {
    const users: DeviceUser[] = [
      {
        type: 'activity',
        id: '10',
        name: 'Watch TV',
        fields: ['deviceIds', 'startSequence', 'powerOnSequence', 'powerOffSequence', 'numpad'],
      },
      { type: 'device', id: '5', name: 'Receiver', field: 'btTriggerDeviceId' },
      { type: 'device', id: '6', name: 'Amp', field: 'commands' },
      {
        type: 'remote_map',
        slot: 1,
        count: 3,
        groups: [
          { type: 'activity', id: '10', name: 'Watch TV', count: 2 },
          { type: 'device_page', id: '5', name: 'Receiver', count: 1 },
        ],
      },
      {
        type: 'bt_remote_map',
        count: 1,
        groups: [{ type: 'no_activity', id: '-1', count: 1 }],
      },
    ];

    expect(usageLines(users)).toEqual([
      {
        text: 'Activity Watch TV: device list, turn-on steps, power steps, numpad',
        href: '#/activities/10/edit',
      },
      { text: 'Bluetooth reconnect of Receiver', href: '#/devices/5/settings' },
      { text: 'Home Assistant commands of Amp', href: '#/devices/6/commands' },
      {
        text: 'Remote in slot 1: 2 keys in Watch TV, 1 key in the Receiver page',
        href: '#/settings/remotes/1/buttons',
      },
      { text: 'Bluetooth remote: 1 key in the default page', href: '#/settings/remotes/b25' },
    ]);
  });

  it('counts the keys of a Hub that does not group them, and names an activity by id', () => {
    expect(
      usageLines([
        { type: 'remote_map', slot: 2, count: 46 },
        { type: 'activity', id: '11' },
      ]).map((line) => line.text),
    ).toEqual(['Remote in slot 2: 46 keys', 'Activity 11']);
  });
});
