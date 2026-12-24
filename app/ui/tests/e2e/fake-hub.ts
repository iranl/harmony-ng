/** A Hub for the Remote tests: its activity routes and its socket, driven by the test. */
import type { Page, WebSocketRoute } from '@playwright/test';

const activities = [
  { id: '1001', name: 'Watch TV', type: 'WatchTV', order: 1, deviceIds: ['2001', '2002'] },
  { id: '1002', name: 'Listen to Music', type: 'ListenToMusic', order: 2, deviceIds: ['2002'] },
].map((activity) => ({ ...activity, startSequence: [], stopSequence: [] }));

const named = (...names: string[]) => names.map((name) => ({ name }));

const devices = [
  {
    id: '2001',
    name: 'Living Room TV',
    type: 'IR',
    commands: named(
      'PowerToggle',
      'DirectionUp',
      'DirectionDown',
      'DirectionLeft',
      'DirectionRight',
      'Select',
      'Back',
      'Home',
      'Menu',
      'Exit',
      'ChannelUp',
      'ChannelDown',
      'Play',
      'Pause',
      'Rewind',
      'FastForward',
      'Guide',
      'Info',
      'Red',
      'Green',
      'Yellow',
      'Blue',
      'Source',
      'VolumeUp',
      ...Array.from({ length: 10 }, (_, digit) => `Number${digit}`),
    ),
  },
  {
    id: '2002',
    name: 'Amplifier',
    type: 'IR',
    commands: named('PowerToggle', 'VolumeUp', 'VolumeDown', 'Mute', 'InputHdmi1'),
  },
  // In no activity: each command publishes a pulse on its topic (docs/API.md 8.1).
  {
    id: '2004',
    name: 'Set-top Box',
    type: 'MQTT',
    mqttEnabled: true,
    mqttTopic: '{base_topic}/button/{device}/{command}',
    mqttPulseMs: 1000,
    commands: named('TVGuide'),
  },
];

/** A streaming box linked to a Bluetooth host: Watch TV gets the keyboard and the touchpad. */
const streamer = {
  id: '2003',
  name: 'Streaming Box',
  type: 'BT',
  bdaddr: 'AA:BB:CC:DD:EE:01',
  commands: named('Back', 'Home', 'Select'),
};

type StateCode = 0 | 1 | 2 | 3;

export function activityState(activity: string, state: StateCode, queued: string | null = null) {
  const busy = state === 1 || state === 3;
  return { type: 'activity_state', activity, state, busy, sending: busy, queued };
}

export function step(activity: string, n: number, total: number, desc: string, error?: number) {
  const stateCode = activity === '-1' ? 3 : 1;
  return {
    type: 'activity_progress',
    activity,
    activityId: activity,
    state: stateCode === 3 ? 'stopping' : 'starting',
    stateCode,
    step: n,
    currentStep: n,
    total,
    totalSteps: total,
    desc,
    stepDesc: desc,
    ...(error === undefined ? {} : { error }),
  };
}

export function completed(activity: string, failedSteps = 0) {
  return { ...step(activity, 0, 0, 'Transition completed'), failedSteps };
}

/**
 * A Hub with sign-in off: its REST routes, and a socket that opens with a snapshot of `state`.
 * `cut()` takes it out of reach (socket closed, health failing) until `restore()`. With
 * `bluetooth`, Watch TV has a Bluetooth device too, and the socket acks the Bluetooth actions
 * (keeping them in `frames`) as `btAnswer` says. `more` names further activities, after the two,
 * and `capabilities` what the Hub can do besides the sleep timer.
 */
export async function fakeHub(
  page: Page,
  state = activityState('-1', 0),
  {
    bluetooth = false,
    more = [],
    capabilities = [],
  }: { bluetooth?: boolean; more?: readonly string[]; capabilities?: readonly string[] } = {},
) {
  const all = [
    ...activities,
    ...more.map((name, index) => ({
      ...activities[0]!,
      id: String(1003 + index),
      name,
      order: 3 + index,
    })),
  ];
  const frames: Record<string, unknown>[] = [];
  let btAnswer: { ok: boolean; code?: number; error?: string } = { ok: true };
  const posts: { path: string; body: unknown }[] = [];
  const answers: Record<string, unknown> = {};
  let socket: WebSocketRoute | null = null;
  /** Events sent before the app opened its socket: they follow the snapshot. */
  const waiting: object[] = [];
  const push = (event: object) => socket!.send(JSON.stringify({ ...event, seq: (seq += 1) }));
  let seq = 1;
  let reachable = true;
  let activityReads = 0;

  await page.routeWebSocket('**/ws', (ws) => {
    if (!reachable) return void ws.close();
    socket = ws;
    ws.onMessage((message) => {
      const frame = JSON.parse(String(message)) as Record<string, unknown>;
      if (typeof frame.action !== 'string' || !frame.action.startsWith('bt_')) return;
      frames.push(frame);
      ws.send(
        JSON.stringify({ type: 'ack', action: frame.action, msgId: frame.msgId, ...btAnswer }),
      );
    });
    ws.send(
      JSON.stringify({
        type: 'snapshot',
        hub: {
          hub_name: 'Test Hub',
          hub_id: 'hub-1',
          version: '4.0.0',
          api_version: 2,
          capabilities: ['events', 'snapshot', 'sleep_timer', ...capabilities],
          auth_enabled: false,
          updating: false,
          update_state: 'idle',
          ir_capture: false,
        },
        activity_state: state,
        bt_status: null,
        rf_status: null,
        mqtt_status: null,
        sleep_timer: null,
        config: { files: {} },
        seq,
        ts: 1,
      }),
    );
    waiting.splice(0).forEach(push);
  });
  await page.route('**/health', (route) =>
    reachable
      ? route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } })
      : route.abort('connectionrefused'),
  );
  await page.route('**/api/auth/me', (route) =>
    route.fulfill({ json: { ok: true, auth_enabled: false, authenticated: false } }),
  );
  await page.route('**/api/settings', (route) =>
    route.fulfill({ json: { ok: true, hub_name: 'Test Hub', dry_run: false } }),
  );
  await page.route('**/api/activities', (route) => {
    activityReads += 1;
    const listed = bluetooth
      ? all.map((activity) =>
          activity.id === '1001'
            ? { ...activity, deviceIds: [...activity.deviceIds, streamer.id] }
            : activity,
        )
      : all;
    return route.fulfill({
      json: { activities: listed, currentId: state.activity, state: state.state },
    });
  });
  await page.route('**/api/inventory', (route) =>
    route.fulfill({ json: { devices: bluetooth ? [...devices, streamer] : devices } }),
  );
  // The on-screen buttons saved for Watch TV, as the legacy remote stores them; one of them
  // names a device that is gone.
  const layout = {
    grid: [
      { deviceId: '2001', command: 'Source', label: 'TV input' },
      { deviceId: '2999', command: 'Power', label: 'Old projector' },
    ],
  };
  // A save replaces the stored file, as the Hub does.
  let layouts: unknown = { ok: true, layouts: { activity_1001: layout } };
  await page.route('**/api/ui-remote-layout', (route) => {
    if (route.request().method() !== 'POST') return route.fulfill({ json: layouts });
    layouts = route.request().postDataJSON() as unknown;
    posts.push({ path: 'ui-remote-layout', body: layouts });
    return route.fulfill({ json: { ok: true } });
  });
  const paths = [
    'activity-start',
    'activity-stop',
    'activity-cancel',
    'activity-restart',
    'sleep-timer',
    'ir-send',
  ];
  for (const path of paths) {
    await page.route(`**/api/${path}`, (route) => {
      const body = route.request().postDataJSON() as unknown;
      posts.push({ path, body });
      return route.fulfill({ json: answers[path] ?? { success: true, state: 'starting' } });
    });
  }

  return {
    posts,
    answers,
    frames,
    /** How the socket answers the Bluetooth actions from now on. */
    answerBt(answer: typeof btAnswer) {
      btAnswer = answer;
    },
    reads: () => activityReads,
    /** Pushes events in order, each with the next sequence number. */
    send(...events: object[]) {
      for (const event of events) {
        if (socket) push(event);
        else waiting.push(event);
      }
    },
    cut() {
      reachable = false;
      void socket?.close();
    },
    restore(next: ReturnType<typeof activityState>) {
      reachable = true;
      state = next;
    },
  };
}
