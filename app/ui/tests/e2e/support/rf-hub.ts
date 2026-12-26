import type { Page, WebSocketRoute } from '@playwright/test';

/**
 * A Hub with sign-in off for the Settings, Remotes tests (docs/API.md 7): its answers follow the
 * Hub's contract, with placeholder addresses, its socket pushes `rf_status` events as hub_rf does,
 * and it keeps each slot's button map (7.6). With `preview`, it serves a stand-in for the remote
 * screen renderer at `assets/remote_preview.js`, which draws the view it is asked for.
 */
export const ota = {
  in_progress: false,
  slot: 0,
  status: 0,
  sent_bytes: 0,
  total_bytes: 0,
  sent_chunks: 0,
  total_chunks: 0,
  error: '',
};

export const elite = {
  slot: 1,
  name: 'Harmony Elite (Slot 1)',
  model: 'elite',
  model_name: 'Harmony Elite',
  has_screen: true,
  supports_ota: true,
  active: true,
  in_sync: true,
  address: '12345678',
  rf_address: '12345678',
  sw_version: '4.0.0',
  ota_available: true,
  ota_sent: null,
  needs_usb: false,
  config_version: 34,
  battery: {
    percent: 73,
    charging: true,
    voltage_mv: 4030,
    reported_at: 1797191937,
    restored: false,
  },
  link: {
    frames_rx: 6740,
    acked_sent: 6,
    acked_ok: 6,
    retries: 0,
    naks: 38,
    key_events: 650,
    key_events_lost: 0,
    key_lost_press: 0,
    key_lost_release: 0,
    key_lost_other: 0,
    last_seen_s: 32,
  },
};

export const empty = (slot: number) => ({
  slot,
  name: `Harmony Remote (Slot ${slot})`,
  model: 'unknown',
  model_name: null,
  has_screen: true,
  active: false,
  in_sync: false,
  address: 'None',
  rf_address: 'None',
  sw_version: 'unknown',
  ota_available: false,
  config_version: 0,
});

/** What a Hub with changes to push lists (docs/API.md 7.1), in the Hub's order. */
export const pendingChanges = [
  { kind: 'device', action: 'changed', id: '1', name: 'Living Room TV' },
  { kind: 'device', action: 'added', id: '3', name: 'Projector' },
  { kind: 'activity', action: 'added', id: '101', name: 'Movie' },
  { kind: 'activity', action: 'removed', id: '102', name: 'Radio' },
  {
    kind: 'remote_settings',
    action: 'changed',
    slot: 1,
    fields: ['brightness', 'timeout', 'theme', 'language'],
  },
  { kind: 'remote_buttons', action: 'changed', slot: 1 },
];

export type RfStatus = Record<string, unknown>;

export function rfStatus(extra: RfStatus = {}): RfStatus {
  return {
    running: true,
    ok: true,
    fw_version: 'v39.00',
    paired: true,
    rf_address: 'A1B2C3D4',
    hub_rf_address: 'A1B2C3D4',
    pairing_active: false,
    sync_pending: false,
    sync_pending_slot: 0,
    sync_pending_diff: 'Hub configuration changed. Push settings to sync.',
    hub_config_version: 34,
    ota,
    slots: [elite, empty(2), empty(3), empty(4), empty(5), empty(6)],
    ...extra,
  };
}

export const remoteConfig = {
  slot: 1,
  brightness: 3,
  timeout: 15,
  touchEnabled: true,
  confirmActivity: true,
  gyroEnabled: true,
  btnBacklight: 1,
  nightStart: 22,
  nightEnd: 7,
  capButtonsEnabled: true,
  touchSensitivity: 2,
  language: 'en',
  theme: 'classic',
  layout: 'grid',
  fontSize: 'normal',
  numpadEnabled: true,
  noScreen: false,
  debugLogging: false,
};

export const devices = [
  { id: '1', name: 'Living Room TV', type: 'IR', commands: ['PowerToggle', 'Mute', 'Guide'] },
  {
    id: '2',
    name: 'Amplifier',
    type: 'IR',
    commands: ['VolumeUp', 'VolumeDown', 'Mute', 'DirectionUp', 'DirectionDown', 'Select'],
  },
];

export const activities = [
  { id: '100', name: 'Watch TV', deviceIds: ['1', '2'], startSequence: [], stopSequence: [] },
];

export const companion = {
  ...empty(2),
  name: 'Harmony Companion (Slot 2)',
  model: 'companion',
  model_name: 'Harmony Companion',
  has_screen: false,
  active: true,
  address: '23456789',
  rf_address: '23456789',
};

/**
 * Stands in for tools/remote_render/web/remote_preview.js: it writes on the canvas the screen it
 * is asked to draw, and keeps the last state in `window.previewState`.
 */
const PREVIEW_MODULE = `
// Like the real renderer, it compiles WebAssembly (here the empty module), which the app's
// content security policy must allow.
export async function loadHubRenderer() {
  await WebAssembly.instantiate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]));
  return {};
}
export function writeRemoteConfig() {}
export async function loadTheme() { return true; }
export function remoteActivityId(id) { return String(id); }
export function render(module, canvas, state) {
  window.previewState = state;
  const context = canvas.getContext('2d');
  context.fillStyle = '#0c4a6e';
  context.fillRect(0, 0, 240, 320);
  context.fillStyle = '#ffffff';
  context.font = '24px sans-serif';
  context.fillText(state.view, 24, 48);
}
`;

export interface FakeHub {
  posts: { path: string; body: unknown }[];
  /** Each slot's stored button map, which saves and copies change. */
  maps: Record<string, unknown>;
  /** The renderer URLs the page fetched. */
  previews: string[];
  /** Pushes an `rf_status` event and makes it the answer of `GET /api/rf/status`. */
  push(status: RfStatus): void;
}

export async function fakeHub(
  page: Page,
  {
    maps = {} as Record<string, unknown>,
    preview = false,
    status: initial = rfStatus(),
    layouts: stored = {} as Record<string, unknown>,
  }: {
    maps?: Record<string, unknown>;
    preview?: boolean;
    status?: RfStatus;
    /** The web remotes, by name (docs/API.md 7.6). */
    layouts?: Record<string, unknown>;
  } = {},
): Promise<FakeHub> {
  let status = initial;
  let config: Record<string, unknown> = remoteConfig;
  let seq = 1;
  let socket: WebSocketRoute | null = null;
  const posts: FakeHub['posts'] = [];
  const previews: string[] = [];

  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({ json: { ok: true, auth_enabled: false, authenticated: false } }),
  );
  await page.route('**/api/settings', (route) =>
    route.fulfill({
      json: {
        ok: true,
        hub_name: 'Test Hub',
        dry_run: false,
        update_repo: '',
        update_repo_default: 'https://example.com/ota',
      },
    }),
  );
  await page.route('**/api/services', (route) =>
    route.fulfill({
      json: { ok: true, rf_enabled: true, rf_running: true, bt_enabled: true, bt_running: true },
    }),
  );
  await page.route('**/api/rf/**', async (route) => {
    const request = route.request();
    const url = new URL(request.url());
    if (request.method() === 'POST') {
      posts.push({ path: url.pathname + url.search, body: request.postDataJSON() });
      if (url.pathname === '/api/rf/remote-config') {
        config = request.postDataJSON() as Record<string, unknown>;
      }
      return route.fulfill({ json: { ok: true } });
    }
    if (url.pathname === '/api/rf/remote-config') return route.fulfill({ json: config });
    return route.fulfill({ json: status });
  });
  // The Updates screen: the Hub is current, no plugin is installed.
  await page.route('**/api/update-status', (route) =>
    route.fulfill({
      json: {
        current_version: '4.0.0.24',
        remote_version: '4.0.0.24',
        update_available: false,
        update_state: 'idle',
        channel: 'stable',
      },
    }),
  );
  await page.route('**/api/plugins', (route) => route.fulfill({ json: { ok: true, plugins: [] } }));
  await page.route('**/api/plugins/marketplace*', (route) =>
    route.fulfill({ json: { marketplace: [] } }),
  );
  await page.route('**/api/inventory', (route) => route.fulfill({ json: { devices } }));
  await page.route('**/api/devices', (route) => route.fulfill({ json: { devices } }));
  await page.route('**/api/activities', (route) => route.fulfill({ json: { activities } }));
  // GET /api/rf-mapping, POST /api/rf-mapping-save and /api/rf-mapping-copy (docs/API.md 7.6).
  await page.route(
    (url) => url.pathname.startsWith('/api/rf-mapping'),
    async (route) => {
      const url = new URL(route.request().url());
      const query = url.searchParams;
      if (url.pathname === '/api/rf-mapping') {
        return route.fulfill({ json: maps[query.get('slot')!] ?? { ok: true, mappings: [] } });
      }
      const body = route.request().postDataJSON() as unknown;
      posts.push({ path: url.pathname + url.search, body });
      if (url.pathname === '/api/rf-mapping-save') maps[query.get('slot')!] = body;
      else maps[query.get('to')!] = maps[query.get('from')!] ?? { activities: {}, devices: {} };
      return route.fulfill({ json: { ok: true, copiedMappings: true, copiedSettings: false } });
    },
  );
  let layouts: unknown = { layouts: stored };
  await page.route('**/api/ui-remote-layout', (route) => {
    if (route.request().method() !== 'POST') return route.fulfill({ json: layouts });
    layouts = route.request().postDataJSON() as unknown;
    posts.push({ path: '/api/ui-remote-layout', body: layouts });
    return route.fulfill({ json: { ok: true } });
  });
  await page.route('**/assets/remote_preview.js*', (route) => {
    previews.push(route.request().url());
    return preview
      ? route.fulfill({ contentType: 'text/javascript', body: PREVIEW_MODULE })
      : route.fulfill({ status: 404 });
  });
  await page.routeWebSocket('**/ws', (ws) => {
    socket = ws;
    ws.send(
      JSON.stringify({
        type: 'snapshot',
        hub: { hub_name: 'Test Hub', version: '4.0.0.24', auth_enabled: false },
        activity_state: null,
        bt_status: null,
        rf_status: { type: 'rf_status', ...status },
        mqtt_status: null,
        config: { files: {} },
        seq,
        ts: 1,
      }),
    );
  });

  return {
    posts,
    maps,
    previews,
    push(next) {
      status = next;
      seq += 1;
      // Before the app opened its socket, the snapshot brings it.
      socket?.send(JSON.stringify({ type: 'rf_status', seq, ts: seq, ...next }));
    },
  };
}
