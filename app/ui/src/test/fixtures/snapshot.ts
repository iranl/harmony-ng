import type { HubSnapshot } from '../../lib/services/types';
import { activityStateFixture } from './activityState';
import { btStatusFixture } from './btStatus';
import { deviceStateOnFixture, deviceStateUnknownFixture } from './deviceState';
import { haBridgeStateFixture } from './haBridge';
import { mqttStatusFixture } from './mqttStatus';
import { rfStatusFixture } from './rfStatus';
import { sleepTimerStateFixture } from './sleepTimer';

/**
 * The first frame after the upgrade, docs/API.md 10.14. It carries the last pushed payload of
 * each state and the bus sequence at snapshot time.
 */
export const snapshotFixture = {
  type: 'snapshot',
  hub: {
    hub_name: 'Test Hub',
    hub_id: '20140101120000-000001',
    version: '2.4.2',
    api_version: 2,
    capabilities: [
      'events',
      'snapshot',
      'ws_auth',
      'ws_keepalive',
      'ir_raw',
      'ir_capture',
      'mdns',
      'legacy',
      'mqtt_v2',
      'rf_wake',
      'update_state',
      'ha_bridge',
      'backup_secrets',
    ],
    legacy_enabled: false,
    mdns_enabled: true,
    boot_time: 1762352379,
    ir_capture: false,
    updating: false,
    update_state: 'idle',
    auth_enabled: false,
    uptime_sec: 34821,
  },
  activity_state: activityStateFixture,
  bt_status: btStatusFixture,
  rf_status: rfStatusFixture,
  mqtt_status: mqttStatusFixture,
  ha_bridge: haBridgeStateFixture,
  sleep_timer: sleepTimerStateFixture,
  device_state: [deviceStateOnFixture, deviceStateUnknownFixture],
  config: {
    files: {
      devices: 1762387000,
      activities: 1762387000,
      settings: 1762380000,
      remote_map: 1762387000,
      remote_layouts: 1762387000,
    },
  },
  seq: 42,
  ts: 1762387200,
} satisfies HubSnapshot;

/** A Hub that has not pushed a state yet: snapshot state members are null (docs/API.md 10.14). */
export const emptySnapshotFixture = {
  type: 'snapshot',
  hub: {
    hub_name: 'Test Hub',
    hub_id: '20140101120000-000001',
    version: '2.4.2',
    api_version: 2,
    capabilities: ['events', 'snapshot'],
    legacy_enabled: false,
    mdns_enabled: false,
    boot_time: null,
    ir_capture: false,
    updating: false,
    update_state: 'idle',
    auth_enabled: false,
    uptime_sec: 0,
  },
  activity_state: null,
  bt_status: null,
  rf_status: null,
  mqtt_status: null,
  config: { files: {} },
  seq: 0,
  ts: 1762387200,
} satisfies HubSnapshot;

/** A snapshot of a Hub that also has these capabilities. */
export const snapshotWith = (...capabilities: string[]): HubSnapshot => ({
  ...snapshotFixture,
  hub: {
    ...snapshotFixture.hub,
    capabilities: [...snapshotFixture.hub.capabilities, ...capabilities],
  },
});
