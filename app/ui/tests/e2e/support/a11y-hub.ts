import type { Page } from '@playwright/test';
import type { ActivityStateEvent } from '../../../src/lib/services/types.ts';
import { activitiesFixture } from '../../../src/test/fixtures/activities.ts';
import { activityHelpFixture } from '../../../src/test/fixtures/activityHelp.ts';
import { activityStateRunningFixture } from '../../../src/test/fixtures/activityState.ts';
import { haBridgeIconsFixture, haBridgeStateFixture } from '../../../src/test/fixtures/haBridge.ts';
import { hubStatusFixture } from '../../../src/test/fixtures/hubStatus.ts';
import { customIconsFixture, iconNamesFixture } from '../../../src/test/fixtures/icons.ts';
import { inventoryFixture } from '../../../src/test/fixtures/inventory.ts';
import { mqttStatusResponseFixture } from '../../../src/test/fixtures/mqttStatus.ts';
import { networkStatusFixture } from '../../../src/test/fixtures/network.ts';
import { marketplaceFixture, pluginsFixture } from '../../../src/test/fixtures/plugins.ts';
import { remoteConfigFixture } from '../../../src/test/fixtures/rfRemoteConfig.ts';
import { rfStatusFixture } from '../../../src/test/fixtures/rfStatus.ts';
import { hubSettingsFixture } from '../../../src/test/fixtures/settings.ts';
import { snapshotFixture, snapshotWith } from '../../../src/test/fixtures/snapshot.ts';

/**
 * `GET` answers of a Hub with sign-in off, from the unit test fixtures where they exist. The
 * accessibility audit reads screens full of content, so every screen it visits has its data.
 */
const answers: Record<string, unknown> = {
  '/health': { service: 'hub_daemon', status: 'ok', version: '2.4.2' },
  '/api/auth/me': { ok: true, auth_enabled: false, authenticated: false },
  '/api/activities': activitiesFixture,
  '/api/activity/help': activityHelpFixture,
  '/api/inventory': {
    ...inventoryFixture,
    // One without commands, for the last step of the add-a-device wizard.
    devices: [
      ...inventoryFixture.devices,
      { id: '2006', name: 'Soundbar', type: 'IR', commands: [] },
    ],
  },
  '/api/status': hubStatusFixture,
  '/api/settings': hubSettingsFixture,
  '/api/network-status': networkStatusFixture,
  '/api/mqtt-status': mqttStatusResponseFixture,
  '/api/ha-bridge': { ok: true, ...haBridgeStateFixture },
  '/api/ha-bridge/icons': haBridgeIconsFixture,
  '/api/plugins': pluginsFixture,
  '/api/plugins/marketplace': marketplaceFixture,
  '/api/plugins/repositories': { ok: true, repositories: [] },
  '/api/rf/status': rfStatusFixture,
  '/api/rf/remote-config': remoteConfigFixture,
  '/api/rf-mapping': {
    activities: {
      '-1': {
        VolumeMute: { type: 'command', action: 'device_cmd', deviceId: '2001', command: 'Mute' },
      },
    },
  },
  '/api/bt-status': snapshotFixture.bt_status,
  '/api/icons': iconNamesFixture,
  '/api/custom-icons': customIconsFixture,
  '/api/services': {
    ok: true,
    rf_enabled: true,
    rf_running: true,
    bt_enabled: true,
    bt_running: true,
  },
  // One on-screen button in each colour
  '/api/ui-remote-layout': {
    ok: true,
    layouts: {
      activity_1001: {
        grid: [
          { deviceId: '2001', command: 'Input HDMI 1', label: 'HDMI 1', variant: 'primary' },
          { deviceId: '2002', command: 'PowerToggle', label: 'Player', variant: 'accent' },
          { deviceId: '2005', command: 'Toggle', label: 'Lamp', variant: 'warning' },
          { deviceId: '2001', command: 'PowerOff', label: 'TV off', variant: 'danger' },
        ],
      },
    },
  },
  '/api/users': {
    ok: true,
    auth_enabled: true,
    users: [
      { username: 'admin', role: 'admin' },
      { username: 'guest', role: 'user' },
    ],
  },
  '/api/auth/tokens': { ok: true, tokens: [] },
  '/api/ssh-keys': {
    ok: true,
    auth_enabled: true,
    max_keys: 16,
    keys: [
      {
        type: 'ssh-ed25519',
        fingerprint: 'SHA256:uNiVztksCsDhcc0u9e8BujQXVUpKZIDTMczCvj3tD2s',
        comment: 'admin@laptop',
      },
    ],
  },
  '/api/auth/oidc/config': {
    ok: true,
    enabled: true,
    usable: true,
    auth_enabled: true,
    issuer: 'https://id.example/realms/home',
    client_id: 'harmony-hub',
    has_client_secret: true,
    redirect_uri: 'http://hub.test/api/auth/oidc/callback',
    scopes: 'profile',
    username_claim: 'preferred_username',
    role_claim: 'groups',
    admin_values: ['hub-admins'],
    user_values: ['hub-users'],
    label: 'Keycloak',
  },
  '/api/update-status': {
    current_version: '2.4.2',
    remote_version: 'v2.4.2',
    update_available: false,
    updating: false,
    update_state: 'idle',
    channel: 'stable',
    // Checked an hour ago, as a Hub that checks by itself: the app does not ask on open.
    last_check: Math.floor(Date.now() / 1000) - 3600,
  },
  '/api/system-info': {
    ok: true,
    uptime: '1d 4h 12m (101520s)',
    loadavg: '0.42 0.30 0.25 1/80 1234',
    kernel: 'Linux version 6.18.65-harmony (gcc 12.4.0) #1 Thu Dec 10',
    firmware: '4.15.600',
    version: '2.4.2',
    commit: 'abc1234',
    build_time: '2026-12-10',
    mem_total_kb: 61440,
    mem_free_kb: 10240,
    mem_available_kb: 30720,
    zram_available: true,
    swap_total_kb: 32768,
    swap_free_kb: 24576,
    swap_used_kb: 8192,
    log_level: 1,
  },
  '/api/disk-space': {
    ok: true,
    total_kb: 102400,
    free_kb: 51200,
    used_kb: 51200,
    cache_total_kb: 102400,
    cache_free_kb: 51200,
    cache_used_kb: 51200,
    cache_shared: true,
  },
  '/api/usb-storage': { ok: true, mode: 'flash', disks: [], busy: false, message: '' },
  '/api/kernel-packages': { ok: true, build: '', packages: [], busy: false, message: '' },
  '/api/logs': { ok: true, source: 'daemon', logs: 'hub_daemon: started' },
};

const isHubRoute = (url: URL) => url.pathname === '/health' || url.pathname.startsWith('/api/');

/**
 * Answers `answers` and opens the socket with the snapshot fixture, Watch TV running unless
 * `activityState` says otherwise, on a Hub with the sleep timer (the banner's widest state), Fix it
 * and the rules of a step;
 * anything else gets a 404, as from a Hub that does not know the route. Writes are not part of the
 * audit.
 */
export async function a11yHub(
  page: Page,
  activityState: ActivityStateEvent = activityStateRunningFixture,
): Promise<void> {
  await page.route(isHubRoute, (route) => {
    const answer = answers[new URL(route.request().url()).pathname];
    return answer === undefined
      ? route.fulfill({ status: 404, json: {} })
      : route.fulfill({ json: answer });
  });
  const snapshot = snapshotWith('sleep_timer', 'activity_help_fix', 'fsm');
  await page.routeWebSocket('**/ws', (ws) =>
    ws.send(JSON.stringify({ ...snapshot, activity_state: activityState })),
  );
}
