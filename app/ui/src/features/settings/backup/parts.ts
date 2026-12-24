import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import type { BackupSecret } from '../../../lib/services/types';

const partKeys: Readonly<Record<string, MessageKey>> = {
  bundle: 'backup_part.bundle',
  devices: 'backup_part.devices',
  activities: 'backup_part.activities',
  settings: 'backup_part.settings',
  mqtt: 'backup_part.mqtt',
  network: 'backup_part.network',
  wifi: 'backup_part.wifi',
  bluetooth: 'backup_part.bluetooth',
  bt_remote_map: 'backup_part.bt_remote_map',
  rf_slot_map: 'backup_part.rf_slot_map',
  ui_remote_layout: 'backup_part.ui_remote_layout',
  auth: 'backup_part.auth',
  users: 'backup_part.users',
  hub_id: 'backup_part.hub_id',
  bt_host_profiles: 'backup_part.bt_host_profiles',
  ha_icons: 'backup_part.ha_icons',
  btstack_keys: 'backup_part.btstack_keys',
};

/** The name of a backup type or of a section of the full backup, in the user's language. */
export function partLabel(key: string): string {
  const slot = /^remote_slot([1-6])_map$/.exec(key);
  if (slot) return t('backup_part.remote_slot_map', { slot: slot[1] });
  const label = partKeys[key];
  return label ? t(label) : key;
}

/** Whose passwords and keys these are, each once: a section of the backup, or a device by name. */
export function secretOwners(secrets: readonly BackupSecret[]): string {
  const owners = secrets.map((secret) => secret.name || partLabel(secret.section));
  return [...new Set(owners)].join(', ');
}
