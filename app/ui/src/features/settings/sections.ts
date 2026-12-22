import app from '@phosphor-icons/core/assets/regular/app-window.svg?raw';
import backup from '@phosphor-icons/core/assets/regular/archive.svg?raw';
import bluetooth from '@phosphor-icons/core/assets/regular/bluetooth.svg?raw';
import system from '@phosphor-icons/core/assets/regular/cpu.svg?raw';
import hub from '@phosphor-icons/core/assets/regular/hard-drive.svg?raw';
import hubs from '@phosphor-icons/core/assets/regular/hard-drives.svg?raw';
import images from '@phosphor-icons/core/assets/regular/images.svg?raw';
import integrations from '@phosphor-icons/core/assets/regular/plugs-connected.svg?raw';
import plugins from '@phosphor-icons/core/assets/regular/puzzle-piece.svg?raw';
import users from '@phosphor-icons/core/assets/regular/users.svg?raw';
import updates from '@phosphor-icons/core/assets/regular/arrows-clockwise.svg?raw';
import network from '@phosphor-icons/core/assets/regular/wifi-high.svg?raw';
import type { MessageKey } from '../../lib/i18n/index.svelte';
import { phosphorPaths } from '../../lib/icons/phosphor';
import { remoteIcon } from '../../lib/icons/remote';

export interface SettingsSection {
  /** The page's address: `#/settings/<id>`. */
  readonly id: string;
  readonly titleKey: MessageKey;
  readonly icon: readonly string[];
}

/** The rows of the Settings tab, in the order of docs/UI_DESIGN.md 7.6. */
export const settingsSections: readonly SettingsSection[] = [
  { id: 'hub', titleKey: 'settings.hub', icon: phosphorPaths(hub) },
  { id: 'updates', titleKey: 'settings.updates', icon: phosphorPaths(updates) },
  { id: 'remotes', titleKey: 'settings.remotes', icon: remoteIcon.regular },
  { id: 'bluetooth', titleKey: 'settings.bluetooth', icon: phosphorPaths(bluetooth) },
  { id: 'integrations', titleKey: 'settings.integrations', icon: phosphorPaths(integrations) },
  { id: 'network', titleKey: 'settings.network', icon: phosphorPaths(network) },
  { id: 'plugins', titleKey: 'settings.plugins', icon: phosphorPaths(plugins) },
  { id: 'icons', titleKey: 'icons.title', icon: phosphorPaths(images) },
  { id: 'users', titleKey: 'settings.users', icon: phosphorPaths(users) },
  { id: 'backup', titleKey: 'settings.backup', icon: phosphorPaths(backup) },
  { id: 'system', titleKey: 'settings.system', icon: phosphorPaths(system) },
  { id: 'hubs', titleKey: 'settings.hubs', icon: phosphorPaths(hubs) },
  { id: 'app', titleKey: 'settings.app', icon: phosphorPaths(app) },
];
