import { describe, expect, it } from 'vitest';
import type { Activity, Device, RemoteSlotMap } from '../../../lib/services/types';
import { resolveBinding } from './binding-source';
import {
  activitiesInSlotOrder,
  activityDeviceIds,
  activityDeviceOrder,
  applyOrder,
  devicesInSlotOrder,
  movedId,
  remoteDevices,
  slotDeviceOrder,
  withActivityDeviceOrder,
  withSlotDeviceOrder,
} from './device-order';

const device = (id: string, extra: Partial<Device> = {}): Device =>
  ({ id, name: `Dev ${id}`, type: 'Television', commands: [], ...extra }) as Device;

const devices = ['1', '2', '3', '4'].map((id) => device(id));
const activity = { id: '10', name: 'Watch', deviceIds: ['1', '2', '3'] } as unknown as Activity;
const emptyMap = (): RemoteSlotMap => ({ activities: {}, devices: {}, layers: {} });

describe('applyOrder', () => {
  it('puts the named ids first, in their order, and keeps the rest as they were', () => {
    expect(applyOrder(['1', '2', '3', '4'], ['3', '1'], (id) => id)).toEqual(['3', '1', '2', '4']);
  });

  it('skips unknown and repeated ids and entries that are no id, as the Hub does', () => {
    expect(
      applyOrder(['1', '2', '3'], ['9', '2', '2', null, '', 3, { id: '1' }], (id) => id),
    ).toEqual(['2', '3', '1']);
  });

  it('keeps the default order for no list, an empty one or one that is no array', () => {
    for (const order of [undefined, [], 'not a list']) {
      expect(applyOrder(['1', '2'], order, (id) => id)).toEqual(['1', '2']);
    }
  });
});

describe('the remote and activity orders in a map', () => {
  it('reads the remote order, numbers as ids', () => {
    const map = { ...emptyMap(), deviceOrder: ['3', 2] };
    expect(slotDeviceOrder(map)).toEqual(['3', '2']);
    expect(devicesInSlotOrder(map, devices).map((d) => d.id)).toEqual(['3', '2', '1', '4']);
  });

  it("orders an activity's devices by its own list, then its deviceIds", () => {
    const map = withActivityDeviceOrder(emptyMap(), '10', ['3', '4']);
    expect(activityDeviceOrder(map, '10')).toEqual(['3', '4']);
    // 4 is not one of the activity's devices: skipped
    expect(activityDeviceIds(map, activity)).toEqual(['3', '1', '2']);
    expect(activitiesInSlotOrder(map, [activity])[0]!.deviceIds).toEqual(['3', '1', '2']);
    expect(activitiesInSlotOrder(emptyMap(), [activity])[0]).toBe(activity);
  });

  it('stores the whole list, and null removes the key', () => {
    let map = withSlotDeviceOrder(emptyMap(), ['2', '1', '3', '4']);
    expect(map['deviceOrder']).toEqual(['2', '1', '3', '4']);
    map = withSlotDeviceOrder(map, null);
    expect('deviceOrder' in map).toBe(false);
  });

  it("keeps an activity's bindings when its order goes, and drops an entry left empty", () => {
    const bound: RemoteSlotMap = {
      ...emptyMap(),
      activities: { '10': { VolumeUp: { deviceId: '1', command: 'VolumeUp' } } },
    };
    const ordered = withActivityDeviceOrder(bound, '10', ['2', '1']);
    expect(ordered.activities['10']).toEqual({
      VolumeUp: { deviceId: '1', command: 'VolumeUp' },
      deviceOrder: ['2', '1'],
    });
    expect(withActivityDeviceOrder(ordered, '10', null).activities['10']).toEqual({
      VolumeUp: { deviceId: '1', command: 'VolumeUp' },
    });
    const only = withActivityDeviceOrder(emptyMap(), '11', ['1']);
    expect('11' in withActivityDeviceOrder(only, '11', null).activities).toBe(false);
  });

  it('leaves the keys the other activities inherit as they were', () => {
    // A map without `-1`: its only activity is the fallback of the others and of Off.
    const volume = { deviceId: '1', command: 'VolumeUp' };
    const map: RemoteSlotMap = { ...emptyMap(), activities: { '10': { VolumeUp: volume } } };
    const inherited = (of: RemoteSlotMap) =>
      ['11', '12', '-1'].map(
        (activityId) =>
          resolveBinding(
            of,
            { scope: 'activity', activityId, deviceId: '', layer: '' },
            'VolumeUp',
            devices,
          ).binding,
      );
    expect(inherited(map)).toEqual([volume, volume, volume]);
    const ordered = withActivityDeviceOrder(map, '11', ['2', '1']);
    expect(inherited(ordered)).toEqual([volume, volume, volume]);
    expect(inherited(withActivityDeviceOrder(ordered, '11', null))).toEqual([
      volume,
      volume,
      volume,
    ]);
    // The order stays the activity's own: it is not copied to the fallback.
    const own = withActivityDeviceOrder(map, '10', ['2', '1']);
    const both = withActivityDeviceOrder(own, '11', ['1', '2']);
    expect(both.activities['-1']).toEqual({ VolumeUp: volume });
  });
});

describe('movedId', () => {
  it('swaps with the neighbour, and does nothing past either end', () => {
    expect(movedId(['1', '2', '3'], 1, -1)).toEqual(['2', '1', '3']);
    expect(movedId(['1', '2', '3'], 1, 1)).toEqual(['1', '3', '2']);
    expect(movedId(['1', '2', '3'], 0, -1)).toEqual(['1', '2', '3']);
    expect(movedId(['1', '2', '3'], 2, 1)).toEqual(['1', '2', '3']);
  });
});

describe('remoteDevices', () => {
  it('leaves out the devices the Hub does not push to a remote', () => {
    const list = [
      device('1'),
      device('2', { hideOnRemote: true }),
      device('3', { type: 'HomeAssistant', ha: { key: 'light.kitchen' } }),
      device('4', { type: 'HomeAssistant' }),
    ];
    expect(remoteDevices(list).map((d) => d.id)).toEqual(['1', '4']);
  });
});
