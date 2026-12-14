import { describe, expect, it } from 'vitest';
import type { Activity, Device } from '../../lib/services/types';
import { activityDevices, commandNames, sortedActivities } from './remote-model';

const activity = (id: string, order: number, deviceIds: string[] = []): Activity => ({
  id,
  name: id,
  order,
  deviceIds,
  startSequence: [],
  stopSequence: [],
});
const device = (id: string, extra: Partial<Device> = {}): Device => ({
  id,
  name: id,
  type: 'Television',
  commands: [],
  ...extra,
});

describe('remote model', () => {
  it('sorts activities by Display Order and keeps ties in place', () => {
    const sorted = sortedActivities([activity('b', 2), activity('a', 1), activity('c', 2)]);
    expect(sorted.map((a) => a.id)).toEqual(['a', 'b', 'c']);
  });

  it('lists the activity devices in its order, without hidden ones', () => {
    const devices = [device('tv'), device('amp'), device('hidden', { hideOnRemote: true })];
    const result = activityDevices(activity('x', 1, ['amp', 'missing', 'hidden', 'tv']), devices);
    expect(result.map((d) => d.id)).toEqual(['amp', 'tv']);
  });

  it('reads command names from objects and plain names, once each', () => {
    const tv = device('tv', {
      commands: [{ name: 'PowerOn' }, 'Mute', { name: 'Mute' }, { name: '' }],
    });
    expect(commandNames(tv)).toEqual(['PowerOn', 'Mute']);
  });
});
