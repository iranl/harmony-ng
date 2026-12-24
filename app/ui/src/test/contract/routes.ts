import { getAccessTokens, getAccounts } from '../../lib/services/access';
import { getActivities } from '../../lib/services/activities';
import { exportBackup } from '../../lib/services/backup';
import { getBtStatus } from '../../lib/services/bluetooth';
import { getBtRemoteMap, getBtRemoteStatus } from '../../lib/services/bt-remote';
import { getButtonMap } from '../../lib/services/button-maps';
import { getInventory } from '../../lib/services/devices';
import { getHaBridge, getHaIcons } from '../../lib/services/ha-bridge';
import type { HubHttpClient } from '../../lib/services/http';
import { getHubSettings } from '../../lib/services/hubSettings';
import { getCustomIcons, getIconNames } from '../../lib/services/icons';
import { getKernelPackages } from '../../lib/services/kernelPackages';
import { getMqttStatus } from '../../lib/services/mqtt';
import { getNetworkStatus, scanWifi } from '../../lib/services/network';
import { getMarketplace, getPlugins, getRepositories } from '../../lib/services/plugins';
import { getRemoteLayouts } from '../../lib/services/remote-layouts';
import { getRemoteConfig, getRfStatus } from '../../lib/services/rf';
import {
  getDiskSpace,
  getHubStatus,
  getLogs,
  getServices,
  getSystemInfo,
  getUsbStorage,
} from '../../lib/services/system';
import { LOG_SOURCES, type HubEventName } from '../../lib/services/types';
import { getDevBuilds, getUpdateStatus } from '../../lib/services/update';
import { isRecord } from '../../lib/util/guards';
import { activitiesFixture } from '../fixtures/activities';
import { activityProgressFixture } from '../fixtures/activityProgress';
import { activityStateFixture } from '../fixtures/activityState';
import { safeBundleFixture } from '../fixtures/backup';
import { btStatusFixture } from '../fixtures/btStatus';
import { buttonFixture } from '../fixtures/button';
import { configChangedFixture } from '../fixtures/configChanged';
import { deviceStateEventFixture } from '../fixtures/deviceState';
import { haBridgeConnectedFixture } from '../fixtures/haBridge';
import { hubStatusFixture } from '../fixtures/hubStatus';
import { customIconsFixture, iconNamesFixture } from '../fixtures/icons';
import { inventoryFixture } from '../fixtures/inventory';
import { irCaptureFixture, irReceivedFixture } from '../fixtures/ir';
import { mqttStatusFixture, mqttStatusResponseFixture } from '../fixtures/mqttStatus';
import { networkStatusFixture, wifiScanFixture } from '../fixtures/network';
import { marketplaceFixture, pluginsFixture } from '../fixtures/plugins';
import { remoteDevicesFixture } from '../fixtures/remote';
import { remoteConfigFixture } from '../fixtures/rfRemoteConfig';
import { rfStatusFixture } from '../fixtures/rfStatus';
import { hubSettingsFixture } from '../fixtures/settings';
import { sleepTimerStartedFixture } from '../fixtures/sleepTimer';
import { snapshotFixture } from '../fixtures/snapshot';
import { updateStateRunningFixture } from '../fixtures/updateState';

/** One GET the app sends, read through the app's own service so its parsing runs too. */
export interface ContractRoute {
  /** `GET /api/inventory`, as the report names it. */
  route: string;
  call: (http: HubHttpClient) => Promise<unknown>;
  /** The type the app gives the service's result (see `typecheck.ts`). */
  type: string;
  /** The fixture the app's tests use for this answer, compared with the raw answer. */
  fixture?: unknown;
  /** The part of the raw answer the fixture stands for, when it is not all of it. */
  select?: (raw: unknown) => unknown;
}

const TYPES = "import('../../lib/services/types')";

/** The type a service function resolves with. */
const resultOf = (module: string, name: string) =>
  `Awaited<ReturnType<typeof import('../../lib/services/${module}').${name}>>`;

const member = (name: string) => (raw: unknown) => (isRecord(raw) ? raw[name] : undefined);

export const CONTRACT_ROUTES: readonly ContractRoute[] = [
  // features/shell/app-version.ts, hub-scan.svelte.ts and HubHttpClient.checkHealth.
  {
    route: 'GET /health',
    call: (http) => http.get('/health', { auth: false }),
    type: `${TYPES}.HealthResponse`,
  },
  {
    route: 'GET /api/status',
    call: (http) => getHubStatus(http),
    type: resultOf('system', 'getHubStatus'),
    fixture: hubStatusFixture,
  },
  {
    route: 'GET /api/system-info',
    call: getSystemInfo,
    type: resultOf('system', 'getSystemInfo'),
  },
  { route: 'GET /api/disk-space', call: getDiskSpace, type: resultOf('system', 'getDiskSpace') },
  { route: 'GET /api/usb-storage', call: getUsbStorage, type: resultOf('system', 'getUsbStorage') },
  // Also read by rf.ts with the same type.
  { route: 'GET /api/services', call: getServices, type: resultOf('system', 'getServices') },
  ...LOG_SOURCES.map((source) => ({
    route: `GET /api/logs?source=${source}`,
    call: (http: HubHttpClient) => getLogs(http, source),
    type: resultOf('system', 'getLogs'),
  })),
  {
    route: 'GET /api/settings',
    call: getHubSettings,
    type: resultOf('hubSettings', 'getHubSettings'),
    fixture: hubSettingsFixture,
  },
  {
    route: 'GET /api/network-status',
    call: getNetworkStatus,
    type: resultOf('network', 'getNetworkStatus'),
    fixture: networkStatusFixture,
  },
  {
    route: 'GET /api/wifi-scan',
    call: scanWifi,
    type: resultOf('network', 'scanWifi'),
    fixture: wifiScanFixture,
  },
  // Also read by features/settings/system/overview.ts with the same type.
  {
    route: 'GET /api/activities',
    call: getActivities,
    type: resultOf('activities', 'getActivities'),
    fixture: activitiesFixture,
  },
  // The transition poll of hub.svelte.ts.
  {
    route: 'GET /api/activity',
    call: (http) => http.get('/api/activity'),
    type: `${TYPES}.ActivityCurrentState`,
  },
  {
    route: 'GET /api/inventory',
    call: getInventory,
    type: resultOf('devices', 'getInventory'),
    fixture: inventoryFixture,
  },
  // features/settings/remotes/ScreenPreview.svelte.
  {
    route: 'GET /api/devices',
    call: (http) => http.get('/api/devices'),
    type: `{ devices?: ${TYPES}.Device[] }`,
    fixture: remoteDevicesFixture,
    select: member('devices'),
  },
  {
    route: 'GET /api/icons',
    call: getIconNames,
    type: resultOf('icons', 'getIconNames'),
    fixture: iconNamesFixture,
  },
  {
    route: 'GET /api/custom-icons',
    call: getCustomIcons,
    type: resultOf('icons', 'getCustomIcons'),
    fixture: customIconsFixture,
  },
  { route: 'GET /api/bt-status', call: getBtStatus, type: resultOf('bluetooth', 'getBtStatus') },
  {
    route: 'GET /api/remote-status',
    call: getBtRemoteStatus,
    type: resultOf('bt-remote', 'getBtRemoteStatus'),
  },
  {
    route: 'GET /api/remote-mapping',
    call: getBtRemoteMap,
    type: resultOf('bt-remote', 'getBtRemoteMap'),
  },
  {
    route: 'GET /api/rf-mapping?slot=1',
    call: (http) => getButtonMap(http, 1),
    type: resultOf('button-maps', 'getButtonMap'),
  },
  { route: 'GET /api/rf/status', call: getRfStatus, type: resultOf('rf', 'getRfStatus') },
  {
    route: 'GET /api/rf/remote-config?slot=1',
    call: (http) => getRemoteConfig(http, 1),
    type: resultOf('rf', 'getRemoteConfig'),
    fixture: remoteConfigFixture,
  },
  {
    route: 'GET /api/mqtt-status',
    call: getMqttStatus,
    type: resultOf('mqtt', 'getMqttStatus'),
    fixture: mqttStatusResponseFixture,
  },
  { route: 'GET /api/ha-bridge', call: getHaBridge, type: resultOf('ha-bridge', 'getHaBridge') },
  {
    route: 'GET /api/ha-bridge/icons',
    call: getHaIcons,
    type: resultOf('ha-bridge', 'getHaIcons'),
  },
  {
    route: 'GET /api/kernel-packages',
    call: getKernelPackages,
    type: resultOf('kernelPackages', 'getKernelPackages'),
  },
  {
    route: 'GET /api/ui-remote-layout',
    call: getRemoteLayouts,
    type: resultOf('remote-layouts', 'getRemoteLayouts'),
  },
  {
    route: 'GET /api/plugins',
    call: getPlugins,
    type: resultOf('plugins', 'getPlugins'),
    fixture: pluginsFixture,
  },
  {
    route: 'GET /api/plugins/marketplace',
    call: (http) => getMarketplace(http),
    type: resultOf('plugins', 'getMarketplace'),
    fixture: marketplaceFixture,
    select: member('marketplace'),
  },
  {
    route: 'GET /api/plugins/repositories',
    call: getRepositories,
    type: resultOf('plugins', 'getRepositories'),
  },
  {
    route: 'GET /api/update-status',
    call: getUpdateStatus,
    type: resultOf('update', 'getUpdateStatus'),
  },
  {
    route: 'GET /api/update-dev-builds',
    call: getDevBuilds,
    type: resultOf('update', 'getDevBuilds'),
  },
  { route: 'GET /api/users', call: getAccounts, type: resultOf('access', 'getAccounts') },
  {
    route: 'GET /api/auth/tokens',
    call: getAccessTokens,
    type: resultOf('access', 'getAccessTokens'),
  },
  // session.svelte.ts and app-token.ts.
  {
    route: 'GET /api/auth/me',
    call: (http) => http.get('/api/auth/me'),
    type: `${TYPES}.AuthMe`,
  },
  {
    route: 'GET /export/bundle',
    call: (http) => exportBackup(http, 'bundle'),
    type: resultOf('backup', 'exportBackup'),
    fixture: safeBundleFixture(),
  },
];

/**
 * GETs the app sends that the check leaves out. `/api/wifi-scan` (a radio scan) and
 * `/api/plugins/marketplace` (a download of the repositories once its cache expired) are read:
 * they make the Hub work, but change nothing.
 */
export const SKIPPED_ROUTES: readonly { route: string; reason: string }[] = [
  { route: 'GET /api/rf/sync', reason: 'makes the remotes redraw their activity display' },
  {
    route: 'GET /api/custom-icons/proxy-fetch',
    reason: 'needs an outside URL for the Hub to download',
  },
];

/** The fixture each pushed event is compared with. */
export const EVENT_FIXTURES = {
  activity_state: activityStateFixture,
  activity_progress: activityProgressFixture,
  config_changed: configChangedFixture,
  button: buttonFixture,
  update_state: updateStateRunningFixture,
  sleep_timer: sleepTimerStartedFixture,
  bt_status: btStatusFixture,
  rf_status: rfStatusFixture,
  mqtt_status: mqttStatusFixture,
  ha_bridge: haBridgeConnectedFixture,
  ir_received: irReceivedFixture,
  ir_capture: irCaptureFixture,
  device_state: deviceStateEventFixture,
} as const satisfies Record<HubEventName, unknown>;

/** The type the app gives a pushed event. */
export const eventType = (name: HubEventName) => `${TYPES}.HubEventMap['${name}']`;

export const SNAPSHOT = { type: `${TYPES}.HubSnapshot`, fixture: snapshotFixture };
