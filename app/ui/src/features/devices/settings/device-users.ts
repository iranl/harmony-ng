import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import type { DeviceUser, DeviceUserGroup } from '../../../lib/services/types';

/**
 * What still uses a device the Hub refused to delete (docs/API.md 3.3, `409`), as lines that say
 * where, each with the page where the use can be removed (docs/UI_INVENTORY.md 7.2.15, 18.06).
 */
export interface UsageLine {
  readonly text: string;
  readonly href: string;
}

const FIELDS: Readonly<Record<string, MessageKey>> = {
  deviceIds: 'device_users.field_devices',
  startSequence: 'device_users.field_start',
  stopSequence: 'device_users.field_stop',
  powerOnSequence: 'device_users.field_power',
  powerOffSequence: 'device_users.field_power',
};

/** "46 keys in Watch TV", "1 key in the Receiver page". */
function keysIn(group: DeviceUserGroup): string {
  const name = group.name || group.id || '';
  const where =
    group.type === 'device_page'
      ? t('device_users.device_page', { name })
      : group.type === 'no_activity'
        ? t('device_users.default_page')
        : name;
  return t('device_users.keys_in', { count: group.count, name: where });
}

function keys(user: Extract<DeviceUser, { count: number }>): string {
  return user.groups?.length
    ? user.groups.map(keysIn).join(', ')
    : t('device_users.keys', { count: user.count });
}

export function usageLines(users: readonly DeviceUser[]): UsageLine[] {
  return users.map((user) => {
    switch (user.type) {
      case 'activity': {
        const fields = [...new Set((user.fields ?? []).map((f) => (FIELDS[f] ? t(FIELDS[f]) : f)))];
        const name = user.name || user.id;
        return {
          text: fields.length
            ? t('device_users.activity', { name, fields: fields.join(', ') })
            : t('device_users.activity_name', { name }),
          href: `#/activities/${encodeURIComponent(user.id)}/edit`,
        };
      }
      case 'device': {
        // Its Bluetooth trigger, or its Home Assistant commands, name the device.
        const commands = user.field === 'commands';
        return {
          text: t(commands ? 'device_users.ha_commands' : 'device_users.bt_trigger', {
            name: user.name || user.id,
          }),
          href: `#/devices/${encodeURIComponent(user.id)}/${commands ? 'commands' : 'settings'}`,
        };
      }
      case 'remote_map':
        return {
          text: t('device_users.slot', { slot: user.slot ?? '', keys: keys(user) }),
          href: `#/settings/remotes/${user.slot ?? ''}/buttons`,
        };
      default:
        return {
          text: t('device_users.bt_remote', { keys: keys(user) }),
          href: '#/settings/remotes/b25',
        };
    }
  });
}
