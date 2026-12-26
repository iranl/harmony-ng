import type { Component } from 'svelte';
import type { MessageKey } from '../i18n/index.svelte';
import { fillPattern, matchPath, normalizePath, type RouteParams } from './match';

export type TabId = 'remote' | 'activities' | 'devices' | 'settings';

/** What the shell passes to every screen: the `:params` its route captured. */
export interface ScreenProps {
  readonly params: RouteParams;
}

/**
 * A screen. One whose route has `:params` declares `let { params }: ScreenProps = $props()`; one
 * that needs none declares no props. The shell passes `params` to both.
 */
export type ScreenComponent = Component<ScreenProps> | Component;

export interface RouteModule {
  default: ScreenComponent;
}

export type RouteLoader = () => Promise<RouteModule>;

/** One screen reachable by URL. `pattern` holds `:param` segments. */
export interface AppRoute {
  readonly name: string;
  readonly pattern: string;
  readonly tab?: TabId;
  readonly titleKey: MessageKey;
  /** A sub-page gets the top bar, and hides the bottom bar on compact screens. */
  readonly subPage?: boolean;
  /** Where the back button goes when there is no in-app history to return to. */
  readonly parent?: string;
  /**
   * Admin only (docs/API.md 11.5): the shell shows "Admin only" instead of the screen to the
   * `user` role, whose calls the Hub would refuse.
   */
  readonly adminOnly?: boolean;
  /**
   * The screen may be wider than a form: `true` in every window (the keypad and the keys beside
   * it), `expanded` in an expanded one only (lists and grids). `--page` and `--page-wide` of
   * tokens.css are the widths.
   */
  readonly wide?: boolean | 'expanded';
  readonly load: RouteLoader;
}

/** An old URL that still has to work. `reason` documents where the address comes from. */
export interface Redirect {
  readonly from: string;
  readonly to: string;
  readonly reason: string;
}

// The component gallery is a development and test tool. Vite replaces these flags at build
// time, so the production bundle contains neither the route nor the gallery chunk.
export const galleryEnabled = import.meta.env.DEV || import.meta.env.MODE === 'test';

// A device's Remote and Commands tabs are one screen: one loader, so the router keeps it mounted.
const loadDeviceScreen: RouteLoader = () => import('../../features/devices/DeviceScreen.svelte');
// A new device, and one of a plugin's type: one wizard, kept mounted between them.
const loadDeviceWizard: RouteLoader = () =>
  import('../../features/devices/new/DeviceWizardScreen.svelte');
const loadAddCommand: RouteLoader = () =>
  import('../../features/devices/add/AddCommandScreen.svelte');

// A remote's buttons and settings are one page, kept mounted between its addresses.
const loadRemotesPage: RouteLoader = () =>
  import('../../features/settings/remotes/RemoteButtonsScreen.svelte');
const loadBtRemote: RouteLoader = () =>
  import('../../features/settings/bt-remote/BtRemoteScreen.svelte');

const tabRoutes: readonly AppRoute[] = [
  {
    name: 'remote',
    pattern: '/remote',
    tab: 'remote',
    titleKey: 'nav.remote',
    wide: true,
    load: () => import('../../features/remote/RemoteScreen.svelte'),
  },
  {
    name: 'remote-edit',
    pattern: '/remote/edit/:id',
    tab: 'remote',
    titleKey: 'remote_edit.title',
    parent: '/remote',
    adminOnly: true,
    wide: true,
    load: () => import('../../features/remote/WebRemoteEditor.svelte'),
  },
  {
    name: 'activities',
    pattern: '/activities',
    tab: 'activities',
    titleKey: 'nav.activities',
    wide: 'expanded',
    load: () => import('../../features/activities/ActivitiesScreen.svelte'),
  },
  {
    name: 'devices',
    pattern: '/devices',
    tab: 'devices',
    titleKey: 'nav.devices',
    wide: 'expanded',
    load: () => import('../../features/devices/DevicesScreen.svelte'),
  },
  {
    name: 'settings',
    pattern: '/settings',
    tab: 'settings',
    titleKey: 'nav.settings',
    wide: 'expanded',
    load: () => import('../../features/settings/SettingsScreen.svelte'),
  },
];

const subPageRoutes: readonly AppRoute[] = [
  {
    name: 'activity-new',
    pattern: '/activities/new',
    tab: 'activities',
    titleKey: 'screen.activity_new',
    subPage: true,
    parent: '/activities',
    adminOnly: true,
    load: () => import('../../features/activities/ActivityEditorScreen.svelte'),
  },
  {
    // A new activity with the devices and steps of another one.
    name: 'activity-copy',
    pattern: '/activities/new/:from',
    tab: 'activities',
    titleKey: 'screen.activity_new',
    subPage: true,
    parent: '/activities',
    adminOnly: true,
    load: () => import('../../features/activities/ActivityEditorScreen.svelte'),
  },
  {
    name: 'activity-editor',
    pattern: '/activities/:id/edit',
    tab: 'activities',
    titleKey: 'screen.activity_editor',
    subPage: true,
    parent: '/activities',
    adminOnly: true,
    load: () => import('../../features/activities/ActivityEditorScreen.svelte'),
  },
  {
    // Before the device's route, whose `:id` would take `new`.
    name: 'device-new',
    pattern: '/devices/new',
    tab: 'devices',
    titleKey: 'screen.device_new',
    subPage: true,
    parent: '/devices',
    adminOnly: true,
    load: loadDeviceWizard,
  },
  {
    // From a plugin's card (docs/UI_INVENTORY.md 15.03): the plugin's device type.
    name: 'device-new-plugin',
    pattern: '/devices/new/plugin/:plugin',
    tab: 'devices',
    titleKey: 'screen.device_new',
    subPage: true,
    parent: '/devices',
    adminOnly: true,
    load: loadDeviceWizard,
  },
  {
    // The wizard's last step, once the device exists: its own address, so a reload stays on it and
    // Back cannot reach the steps that created the device. `:start` is `type` or `template`.
    name: 'device-new-commands',
    pattern: '/devices/new/:start/commands/:id',
    tab: 'devices',
    titleKey: 'screen.device_new',
    subPage: true,
    parent: '/devices',
    adminOnly: true,
    load: () => import('../../features/devices/new/CommandsStepScreen.svelte'),
  },
  {
    // The device tools (docs/UI_DESIGN.md 7.5): sends to devices, open to every role.
    name: 'ir-lab',
    pattern: '/devices/tools/ir-lab',
    tab: 'devices',
    titleKey: 'screen.ir_lab',
    subPage: true,
    parent: '/devices',
    load: () => import('../../features/devices/tools/IrLabScreen.svelte'),
  },
  {
    // Bluetooth keys, text and mouse are open to every role; saving a macro is the admin's.
    name: 'bt-keyboard',
    pattern: '/devices/tools/bt-keyboard',
    tab: 'devices',
    titleKey: 'screen.bt_keyboard',
    subPage: true,
    parent: '/devices',
    load: () => import('../../features/devices/tools/BtKeyboardScreen.svelte'),
  },
  {
    // The IR capture mode is admin only (docs/API.md 5.5).
    name: 'capture-monitor',
    pattern: '/devices/tools/capture',
    tab: 'devices',
    titleKey: 'screen.capture_monitor',
    subPage: true,
    parent: '/devices',
    adminOnly: true,
    load: () => import('../../features/devices/tools/CaptureMonitorScreen.svelte'),
  },
  {
    // Combining devices rewrites the configuration: admin only (docs/API.md 3.11).
    name: 'combine-devices',
    pattern: '/devices/tools/combine',
    tab: 'devices',
    titleKey: 'screen.combine_devices',
    subPage: true,
    parent: '/devices',
    adminOnly: true,
    load: () => import('../../features/devices/tools/CombineDevicesScreen.svelte'),
  },
  {
    // Before the device's route, whose `:id` would take `hidden`.
    name: 'hidden-devices',
    pattern: '/devices/hidden',
    tab: 'devices',
    titleKey: 'screen.hidden_devices',
    subPage: true,
    parent: '/devices',
    wide: 'expanded',
    load: () => import('../../features/devices/HiddenDevicesScreen.svelte'),
  },
  {
    name: 'device',
    pattern: '/devices/:id',
    tab: 'devices',
    titleKey: 'screen.device',
    subPage: true,
    parent: '/devices',
    wide: 'expanded',
    load: loadDeviceScreen,
  },
  {
    name: 'device-controls',
    pattern: '/devices/:id/controls',
    tab: 'devices',
    titleKey: 'screen.device',
    subPage: true,
    wide: true,
    parent: '/devices',
    load: loadDeviceScreen,
  },
  {
    // The device page on its Commands tab.
    name: 'device-commands',
    pattern: '/devices/:id/commands',
    tab: 'devices',
    titleKey: 'screen.device',
    subPage: true,
    parent: '/devices',
    wide: 'expanded',
    load: loadDeviceScreen,
  },
  {
    // The creators of a device's commands, on one of its transports (a combined device's key).
    name: 'device-command-add',
    pattern: '/devices/:id/commands/add/:transport',
    tab: 'devices',
    titleKey: 'command_add.title',
    subPage: true,
    parent: '/devices/:id/commands',
    adminOnly: true,
    load: loadAddCommand,
  },
  {
    // The same on one of the infrared creators: learn, paste, archive or community.
    name: 'device-command-add-view',
    pattern: '/devices/:id/commands/add/:transport/:view',
    tab: 'devices',
    titleKey: 'command_add.title',
    subPage: true,
    parent: '/devices/:id/commands',
    adminOnly: true,
    load: loadAddCommand,
  },
  {
    name: 'device-settings',
    pattern: '/devices/:id/settings',
    tab: 'devices',
    titleKey: 'screen.device_settings',
    subPage: true,
    parent: '/devices/:id',
    adminOnly: true,
    load: () => import('../../features/devices/settings/DeviceSettingsScreen.svelte'),
  },
  {
    name: 'settings-users',
    pattern: '/settings/users',
    tab: 'settings',
    titleKey: 'settings.users',
    subPage: true,
    parent: '/settings',
    load: () => import('../../features/settings/users/UsersScreen.svelte'),
  },
  {
    // Which Hub this app talks to is kept on this device: open to every role.
    name: 'settings-hubs',
    pattern: '/settings/hubs',
    tab: 'settings',
    titleKey: 'settings.hubs',
    subPage: true,
    parent: '/settings',
    load: () => import('../../features/settings/hubs/HubsScreen.svelte'),
  },
  {
    name: 'settings-icons',
    pattern: '/settings/icons',
    tab: 'settings',
    titleKey: 'icons.title',
    subPage: true,
    adminOnly: true,
    parent: '/settings',
    load: () => import('../../features/icons/CustomIconsSettingsPanel.svelte'),
  },
  {
    // The app's own preferences (theme, language), kept on this device: open to every role.
    name: 'settings-app',
    pattern: '/settings/app',
    tab: 'settings',
    titleKey: 'settings.app',
    subPage: true,
    parent: '/settings',
    load: () => import('../../features/settings/AppSettingsScreen.svelte'),
  },
  {
    name: 'settings-plugins',
    pattern: '/settings/plugins',
    tab: 'settings',
    titleKey: 'settings.plugins',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    wide: 'expanded',
    load: () => import('../../features/settings/plugins/PluginsScreen.svelte'),
  },
  {
    name: 'settings-plugin-setup',
    pattern: '/settings/plugins/:plugin/setup',
    tab: 'settings',
    titleKey: 'plugins.setup_title',
    subPage: true,
    parent: '/settings/plugins',
    adminOnly: true,
    load: () => import('../../features/settings/plugins/PluginSetupScreen.svelte'),
  },
  {
    name: 'settings-backup',
    pattern: '/settings/backup',
    tab: 'settings',
    titleKey: 'settings.backup',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    load: () => import('../../features/settings/backup/BackupScreen.svelte'),
  },
  {
    name: 'settings-remotes',
    pattern: '/settings/remotes',
    tab: 'settings',
    titleKey: 'settings.remotes',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    load: () => import('../../features/settings/remotes/RemotesScreen.svelte'),
  },
  {
    name: 'settings-hub',
    pattern: '/settings/hub',
    tab: 'settings',
    titleKey: 'settings.hub',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    load: () => import('../../features/settings/hub/HubScreen.svelte'),
  },
  {
    name: 'settings-updates',
    pattern: '/settings/updates',
    tab: 'settings',
    titleKey: 'settings.updates',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    wide: 'expanded',
    load: () => import('../../features/settings/updates/UpdatesScreen.svelte'),
  },
  {
    name: 'settings-network',
    pattern: '/settings/network',
    tab: 'settings',
    titleKey: 'settings.network',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    load: () => import('../../features/settings/network/NetworkScreen.svelte'),
  },
  {
    name: 'settings-integrations',
    pattern: '/settings/integrations',
    tab: 'settings',
    titleKey: 'settings.integrations',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    load: () => import('../../features/settings/integrations/IntegrationsScreen.svelte'),
  },
  {
    name: 'settings-system',
    pattern: '/settings/system',
    tab: 'settings',
    titleKey: 'settings.system',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    load: () => import('../../features/settings/system/SystemScreen.svelte'),
  },
  {
    name: 'settings-bluetooth',
    pattern: '/settings/bluetooth',
    tab: 'settings',
    titleKey: 'settings.bluetooth',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    load: () => import('../../features/settings/bluetooth/BluetoothScreen.svelte'),
  },
  {
    name: 'settings-section',
    pattern: '/settings/:section',
    tab: 'settings',
    titleKey: 'screen.settings_section',
    subPage: true,
    parent: '/settings',
    adminOnly: true,
    load: () => import('../../features/settings/SettingsSectionScreen.svelte'),
  },
  {
    // Before the RF slots' route, whose `:slot` would take `b25`.
    name: 'bt-remote',
    pattern: '/settings/remotes/b25',
    tab: 'settings',
    titleKey: 'screen.bt_remote',
    subPage: true,
    parent: '/settings/remotes',
    adminOnly: true,
    load: loadBtRemote,
  },
  {
    // From another remote's tab: the activity stays.
    name: 'bt-remote-activity',
    pattern: '/settings/remotes/b25/buttons/:activity',
    tab: 'settings',
    titleKey: 'screen.bt_remote',
    subPage: true,
    parent: '/settings/remotes',
    adminOnly: true,
    load: loadBtRemote,
  },
  {
    // The remotes' page at the remote's settings.
    name: 'remote-settings',
    pattern: '/settings/remotes/:slot',
    tab: 'settings',
    titleKey: 'remotes.edit',
    subPage: true,
    parent: '/settings/remotes',
    adminOnly: true,
    wide: 'expanded',
    load: loadRemotesPage,
  },
  {
    // Themes and apps of a Linux 6.18 screen remote (docs/REMOTE_PLUGINS.md).
    name: 'remote-plugins',
    pattern: '/settings/remotes/:slot/plugins',
    tab: 'settings',
    titleKey: 'remote_plugins.title',
    subPage: true,
    parent: '/settings/remotes',
    adminOnly: true,
    load: () => import('../../features/settings/remotes/RemotePluginsScreen.svelte'),
  },
  {
    name: 'remote-buttons',
    pattern: '/settings/remotes/:slot/buttons',
    tab: 'settings',
    titleKey: 'remotes.edit',
    subPage: true,
    parent: '/settings/remotes',
    adminOnly: true,
    wide: 'expanded',
    load: loadRemotesPage,
  },
  {
    // An activity's menu opens the map on that activity (docs/UI_DESIGN.md 7.4, "Buttons").
    name: 'remote-buttons-activity',
    pattern: '/settings/remotes/:slot/buttons/:activity',
    tab: 'settings',
    titleKey: 'remotes.edit',
    subPage: true,
    parent: '/settings/remotes',
    adminOnly: true,
    wide: 'expanded',
    load: loadRemotesPage,
  },
];

const galleryRoute: AppRoute = {
  name: 'gallery',
  pattern: '/dev/gallery',
  titleKey: 'screen.gallery',
  load: () => import('../../features/shell/GalleryScreen.svelte'),
};

export const routes: readonly AppRoute[] = [
  ...tabRoutes,
  ...subPageRoutes,
  ...(galleryEnabled ? [galleryRoute] : []),
];

/**
 * Old addresses. The new web UI used `#/setup`, but the legacy interface people bookmarked
 * (android-app/) uses a bare view id with no slash (`#control`), so both are covered here.
 */
export const redirects: readonly Redirect[] = [
  { from: '/', to: '/remote', reason: 'The app opens on the Remote tab.' },

  // Bare view ids of android-app/src/app/app_activities_state.js.
  {
    from: '/activities',
    to: '/activities',
    reason: 'The legacy activities view already uses the new Activities route.',
  },
  {
    from: '/activity-remote',
    to: '/remote',
    reason: 'The legacy activity remote view is the new Remote tab.',
  },
  {
    from: '/backup',
    to: '/settings/backup',
    reason: 'Backup and restore live under Settings, Backup.',
  },
  {
    from: '/bluetooth',
    to: '/settings/bluetooth',
    reason: 'Bluetooth hosts live under Settings, Bluetooth.',
  },
  {
    from: '/bt-keyboard',
    to: '/devices/tools/bt-keyboard',
    reason: 'The Bluetooth keyboard page, with its host picker and macros, is a device tool.',
  },
  {
    from: '/control',
    to: '/devices',
    reason: 'The legacy control view (device list) is the Devices tab.',
  },
  {
    from: '/hubs',
    to: '/settings/hubs',
    reason: 'Hub management lives under Settings, Hubs.',
  },
  {
    from: '/ir',
    to: '/devices',
    reason: 'IR tools live in the Devices tab.',
  },
  {
    from: '/lab',
    to: '/devices/tools/ir-lab',
    reason: 'The IR lab lives in the Devices tab, Tools.',
  },
  {
    from: '/mqtt',
    to: '/settings/integrations',
    reason: 'MQTT and Home Assistant live under Settings, Integrations.',
  },
  {
    from: '/network',
    to: '/settings/network',
    reason: 'Network settings live under Settings, Network.',
  },
  {
    from: '/overview',
    to: '/settings/system',
    reason: 'The legacy system dashboard is Settings, System.',
  },
  {
    from: '/plugins',
    to: '/settings/plugins',
    reason: 'Plugins and Marketplace live under Settings, Plugins.',
  },
  {
    from: '/remotes',
    to: '/settings/remotes/b25',
    reason: 'The legacy remotes view is the Bluetooth remote, under Settings, Remotes.',
  },
  {
    from: '/rf-remote',
    to: '/settings/remotes',
    reason: 'RF remote configuration lives under Settings, Remotes.',
  },
  {
    from: '/system',
    to: '/settings/system',
    reason: 'System administration lives under Settings, System.',
  },

  // Old setup addresses of the previous web UI (frontend/src/router.js).
  { from: '/setup', to: '/settings', reason: 'The old Setup tab is now Settings.' },
  {
    from: '/setup/activities',
    to: '/activities',
    reason: 'Activity setup moved to the Activities tab.',
  },
  {
    from: '/setup/devices-studio',
    to: '/devices',
    reason: 'Devices Studio moved to the Devices tab.',
  },
  {
    from: '/setup/mqtt',
    to: '/settings/integrations',
    reason: 'MQTT and Home Assistant live under Settings, Integrations.',
  },
  // Every other Setup section of the previous web UI (SETUP_ITEMS in
  // frontend/src/views/setup/index.js, plus its mobile menu), following docs/UI_DESIGN.md 6.3.
  { from: '/setup/menu', to: '/settings', reason: 'The old Setup menu is the Settings tab.' },
  {
    from: '/setup/harmony-search',
    to: '/devices',
    reason: 'The Harmony database search lives in the Devices tab.',
  },
  {
    from: '/setup/ir-lab',
    to: '/devices/tools/ir-lab',
    reason: 'The IR lab lives in the Devices tab, Tools.',
  },
  {
    from: '/setup/rf-remote',
    to: '/settings/remotes',
    reason: 'RF remote configuration lives under Settings, Remotes.',
  },
  {
    from: '/setup/b25-remote',
    to: '/settings/remotes/b25',
    reason: 'The Bluetooth remote lives under Settings, Remotes.',
  },
  {
    from: '/setup/bt-hosts',
    to: '/settings/bluetooth',
    reason: 'Bluetooth hosts live under Settings, Bluetooth.',
  },
  {
    from: '/setup/network',
    to: '/settings/network',
    reason: 'Network settings live under Settings, Network.',
  },
  {
    from: '/setup/backup',
    to: '/settings/backup',
    reason: 'Backup and restore live under Settings, Backup.',
  },
  {
    from: '/setup/system',
    to: '/settings/system',
    reason: 'System administration lives under Settings, System.',
  },
  {
    from: '/setup/plugins',
    to: '/settings/plugins',
    reason: 'Plugins and Marketplace live under Settings, Plugins.',
  },
  {
    from: '/setup/users',
    to: '/settings/users',
    reason: 'Users, passwords and tokens live under Settings, Users and access.',
  },
  {
    from: '/setup/hubs',
    to: '/settings/hubs',
    reason: 'Hub management lives under Settings, Hubs.',
  },
];

export const notFoundRoute: AppRoute = {
  name: 'not-found',
  pattern: '*',
  titleKey: 'nav.not_found',
  load: () => import('../../features/shell/NotFoundScreen.svelte'),
};

export type Resolution =
  | { readonly kind: 'route'; readonly route: AppRoute; readonly params: RouteParams }
  | { readonly kind: 'redirect'; readonly to: string }
  | { readonly kind: 'not-found'; readonly path: string };

/**
 * Resolves a path to a route, a redirect or the not-found screen. Routes are tried in table
 * order, so a specific pattern must be listed before a broader one.
 */
export function resolvePath(
  rawPath: string,
  routeTable: readonly AppRoute[] = routes,
  redirectTable: readonly Redirect[] = redirects,
): Resolution {
  const path = normalizePath(rawPath);

  for (const redirect of redirectTable) {
    const params = matchPath(redirect.from, path);
    if (params !== null) {
      const target = fillPattern(redirect.to, params);
      // A legacy view whose address is already the new route (activities) is not a redirect.
      if (normalizePath(target) !== path) {
        return { kind: 'redirect', to: target };
      }
    }
  }

  for (const route of routeTable) {
    const params = matchPath(route.pattern, path);
    if (params !== null) {
      return { kind: 'route', route, params };
    }
  }

  return { kind: 'not-found', path };
}

/** Whether the screen at `path` is for admins only (`adminOnly`); unknown paths are not. */
export function isAdminOnly(path: string): boolean {
  const resolution = resolvePath(path);
  return resolution.kind === 'route' && resolution.route.adminOnly === true;
}
