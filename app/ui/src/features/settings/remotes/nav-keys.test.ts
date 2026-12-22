import { describe, expect, it } from 'vitest';
import type { Activity, RemoteSlotMap } from '../../../lib/services/types';
import {
  incompleteNavContexts,
  missingNavRoles,
  NAV_KEY_CHOICES,
  navKeysOf,
  navRoleOf,
  withDefaultNavKeys,
  withNavKey,
} from './nav-keys';

const mute = { type: 'command', action: 'device_cmd', deviceId: '2', command: 'Mute' };
const activities = [
  { id: '100', name: 'Watch TV' },
  { id: '-1', name: 'PowerOff' },
] as unknown as Activity[];

describe('nav-keys', () => {
  it('reads the keys of an activity and of Off, "default" as Off when there is no "-1"', () => {
    const map: RemoteSlotMap = {
      activities: {
        default: { VolumeMute: mute, navKeys: { select: 'Ha1', up: 7 } },
        '100': { navKeys: { back: 'Back' } },
      },
    };
    expect(navKeysOf(map, '-1')).toEqual({ select: 'Ha1' });
    expect(navKeysOf(map, '100')).toEqual({ back: 'Back' });
    expect(navRoleOf(map, '100', 'Back')).toBe('back');
    expect(navRoleOf(map, '100', 'Ha1')).toBeNull();
  });

  it('gives a key one role, and drops the entry field when no key is left', () => {
    let map: RemoteSlotMap = { activities: { '-1': { VolumeMute: mute }, '100': {} } };
    map = withNavKey(map, '100', 'up', 'DirectionUp');
    map = withNavKey(map, '100', 'down', 'DirectionUp');
    expect(navKeysOf(map, '100')).toEqual({ down: 'DirectionUp' });
    map = withNavKey(map, '100', 'down', null);
    expect(map.activities['100']).toBeUndefined();
    expect(map.activities['-1']).toEqual({ VolumeMute: mute });
  });

  it("keeps the Off entry's bindings when Off gets its keys", () => {
    const map = withNavKey({ activities: { '-1': { VolumeMute: mute } } }, '-1', 'select', 'Ha1');
    expect(map.activities['-1']).toEqual({ VolumeMute: mute, navKeys: { select: 'Ha1' } });
  });

  it('fills the empty roles with the default keys no other role has', () => {
    const start = withNavKey({ activities: {} }, '100', 'select', 'Ha3');
    const map = withDefaultNavKeys(start, '100');
    expect(navKeysOf(map, '100')).toEqual({
      up: 'RockerUp',
      down: 'RockerDown',
      left: 'Ha2',
      right: 'Ha4',
      select: 'Ha3',
    });
    expect(missingNavRoles(map, '100')).toEqual(['back']);
  });

  it('lists Off and the startable activities that lack a key', () => {
    const map = withDefaultNavKeys({ activities: {} }, '100');
    expect(incompleteNavContexts(map, activities)).toEqual(['-1']);
    expect(incompleteNavContexts(withDefaultNavKeys(map, '-1'), activities)).toEqual([]);
  });

  it('offers the hard keys of the touch remote, not Off', () => {
    expect(NAV_KEY_CHOICES).toContain('Ha1');
    expect(NAV_KEY_CHOICES).toContain('DirectionUp');
    expect(NAV_KEY_CHOICES).not.toContain('PowerOffActivity');
  });
});
