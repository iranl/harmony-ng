/**
 * Wire types for the Hub REST API and its WebSocket event stream.
 *
 * The shapes come from docs/API.md and docs/openapi.yaml (`x-websocket-messages`). Where those
 * documents abbreviate an object with `"...": "..."`, the fields were checked against the legacy
 * client in android-app/src/api/ (read-only reference) and only the fields a client reads are
 * declared here.
 */

import type { HaBridgeStatus } from './ha-bridge';

/** docs/API.md 4.2: 0 idle, 1 starting, 2 running, 3 stopping. */
export type ActivityStateCode = 0 | 1 | 2 | 3;

/** The word that goes with an {@link ActivityStateCode} (docs/API.md 10.8). */
export type ActivityStateName = 'idle' | 'starting' | 'running' | 'stopping';

/**
 * Fields every pushed message carries (docs/API.md 10: `seq` starts at 1 for each daemon run and
 * increases across all types). They are optional because a reply to `get_state` (10.2) and a
 * polled REST state (4.2) carry the same payload without an envelope.
 */
export interface HubEventEnvelope {
  seq?: number;
  /** Unix seconds. */
  ts?: number;
}

/** Current orchestrator state, shared by `GET /api/activity`, `get_state` and `activity_state`. */
export interface ActivityCurrentState {
  /** The running activity id, `"-1"` when idle. */
  activity: string;
  state: ActivityStateCode;
  stateName?: ActivityStateName;
  /** An activity change holds the interlock (docs/API.md 4.2). */
  busy: boolean;
  /** Commands of the last change are still to be sent. */
  sending: boolean;
  /** Id of the request waiting behind the running transition, `null` when none. */
  queued: string | null;
  /** The step that waits for the user's answer (docs/API.md 4.3a). */
  ask?: ActivityStepProblem;
  /** The step that ended the last transition, until the next one or a cancel. */
  failed?: ActivityStepProblem;
}

/** docs/API.md 4.3a. */
export interface ActivityStepProblem {
  /** Where the transition goes, or went. */
  activity: string;
  step: number;
  device: string;
  command: string;
  reason: string;
}

/** docs/API.md 10.8. */
export interface ActivityStateEvent extends ActivityCurrentState, HubEventEnvelope {
  type: 'activity_state';
  msgId?: number;
}

/** What came of a step (docs/API.md 10.9). A newer firmware may send another value. */
export type ActivityStepResult =
  | 'waiting'
  | 'sent'
  | 'acked'
  | 'verified'
  | 'skipped'
  | 'failed'
  // An If step, and the branch that does not run (capability `step_conditions`).
  | 'decided'
  | 'not_taken';

/**
 * docs/API.md 10.9. A step of an activity switch gives one frame when it ends, and one more for
 * each wait before that (`result` `waiting`). `result` to `tail` need the capability `fsm`.
 */
export interface ActivityProgressEvent extends HubEventEnvelope {
  type: 'activity_progress';
  activity: string;
  activityId: string;
  state: string;
  stateCode: ActivityStateCode;
  step: number;
  currentStep: number;
  total: number;
  totalSteps: number;
  desc: string;
  stepDesc: string;
  /** A step whose command could not be sent carries its error code. */
  error?: number;
  /** The `Transition completed` and `Transition failed` frames carry the number of failed steps. */
  failedSteps?: number;
  result?: ActivityStepResult;
  /** The step's criterion, when it names one. */
  complete?: 'sent' | 'acked' | 'timed' | 'verified';
  reason?: string;
  elapsedMs?: number;
  /** The step waits this long at most for the user's answer. */
  askMs?: number;
  /** A step after the Switched marker: it can come after `Transition completed`. */
  tail?: true;
}

/** Configuration files the Hub watches (docs/API.md 10.10). */
export const CONFIG_FILE_NAMES = [
  'devices',
  'activities',
  'settings',
  'remote_map',
  'remote_layouts',
] as const;

export type ConfigFileName = (typeof CONFIG_FILE_NAMES)[number];

/**
 * docs/API.md 10.10. A file written again with the same content is still an event, except
 * `remote_layouts`, which an older Hub never names.
 */
export interface ConfigChangedEvent extends HubEventEnvelope {
  type: 'config_changed';
  files: ConfigFileName[];
}

/**
 * A physical remote key, docs/API.md 10.13. `source` is `remote_rf`, `bt_remote` or `api`;
 * `deviceId` and `command` are present only when the key was mapped to a device command.
 */
export interface ButtonEvent extends HubEventEnvelope {
  type: 'button';
  /** Present only for a key of an RF remote. */
  slot?: number;
  button: string;
  /**
   * `tap`: one event with no release, for a key with a long or double press: its short press, or a
   * long press the Hub saw only at its release.
   */
  action: 'press' | 'release' | 'tap';
  /** Present only for a key with a long or double press. */
  pressType?: 'short' | 'long' | 'double';
  /** Present only for an on-screen button: its position. `button` is then a command's name. */
  screenButton?: number;
  source: string;
  deviceId?: string;
  command?: string;
}

/** docs/API.md 10.13d; the same value as `GET /api/status` `update_state`. */
export type UpdateStateName = 'idle' | 'running' | 'restarting' | 'failed';

/** docs/API.md 10.13d. A firmware update changed state. */
export interface UpdateStateEvent extends HubEventEnvelope {
  type: 'update_state';
  updating: boolean;
  update_state: UpdateStateName;
  /** Present while the Hub keeps a record of the last apply. */
  update_run?: string;
  /** Present only while `restarting`. */
  update_target?: string;
  /** Present only when `failed`. */
  update_error?: string;
  /** What the last check found (docs/API.md 2.1); absent from an older Hub. */
  update_available?: boolean;
  remote_version?: string;
  last_check?: number | null;
}

export interface BtHost {
  addr: string;
  name: string;
  connected: boolean;
  /** Present in `hosts`; the `host` object of docs/API.md 6.1 only carries `pairing`. */
  paired?: boolean;
  pairing?: boolean;
  cid?: number;
  profile?: string;
  pages?: string[];
  paired_pages?: string[];
}

export interface BtRemote {
  connected: boolean;
  addr?: string;
}

export interface BtPin {
  state: 'none' | 'required' | 'waiting';
  addr: string;
  name: string;
  reason?: 'default_refused' | 'wrong_pin' | null;
}

/** The `GET /api/bt-status` payload (docs/API.md 6.1), pushed as `bt_status` (10.11). */
export interface BtStatus {
  ok: boolean;
  running: boolean;
  connected: boolean;
  pairing: boolean;
  backend?: string;
  pid?: number;
  state?: string;
  target?: string;
  last_button?: string;
  last_seen?: number;
  remote?: BtRemote | null;
  host?: BtHost | null;
  pin?: BtPin;
  hosts: BtHost[];
}

export interface BtStatusEvent extends BtStatus, HubEventEnvelope {
  type: 'bt_status';
}

/** The HID pages a `keyboard` host gets (docs/API.md 6.2), in the Hub's order. */
export const BT_PAGES = ['keyboard', 'media', 'mouse'] as const;

export type BtPage = (typeof BT_PAGES)[number];

/** What the Hub pairs as with a new host (docs/API.md 6.2). */
export type BtProfile = 'keyboard' | 'ps3';

/** `POST /api/bt-pairing` turning pairing mode on (docs/API.md 6.2). */
export interface BtPairingRequest {
  /** The name the host sees; not shown for `ps3`. */
  name: string;
  /** The device the new host is linked to. */
  deviceId: string;
  profile: BtProfile;
  /** `keyboard` profile only. */
  pages?: BtPage[];
}

/** A Bluetooth LE remote the last scan found (docs/API.md 6.6). */
export interface BtScanDevice {
  addr?: string;
  bdaddr?: string;
  name?: string;
  rssi?: number;
  pairing?: boolean;
}

/**
 * `GET /api/remote-status` (docs/API.md 6.6): the `bt-status` object, with the pinned remote's
 * address in `bdaddr` and, during and after a scan, `scanning` and the remotes it found. Without a
 * status file the Hub sends only `state`.
 */
export interface BtRemoteStatus extends Partial<Omit<BtStatus, 'connected'>> {
  ok?: boolean;
  running?: boolean;
  bdaddr?: string;
  name?: string;
  scanning?: boolean;
  devices?: BtScanDevice[];
}

/**
 * One key of the Bluetooth remote's map (`bt_remote_map.json`, docs/API.md 6.7), as `hub_btstack`
 * reads it: `action` (older files: `type`), the device or activity in `deviceId` / `activityId`
 * (older: `targetDevice` / `targetActivity`) and the device's `command`. A combined device's
 * command also names its id, transport and plugin (docs/API.md 3.10). Other fields are kept.
 */
export interface BtKeyBinding {
  action?: 'device_cmd' | 'activity_start' | 'activity_stop' | (string & {});
  type?: string;
  deviceId?: string;
  targetDevice?: string;
  command?: string;
  commandId?: string;
  transport?: string;
  plugin?: string;
  activityId?: string;
  targetActivity?: string;
  /** The fixed value of a Home Assistant slider or select (docs/API.md 12.4). */
  value?: number | string;
  /** The layer a `layer_toggle` turns over; none for the activity's own. */
  layer?: string;
  /** The command a `layer_toggle` sends when its layer comes on, and when it goes off. */
  on?: BtKeyBinding;
  off?: BtKeyBinding;
  [key: string]: unknown;
}

/**
 * `GET /api/remote-mapping` (docs/API.md 6.7): each activity's keys by activity id, `-1` for no
 * activity running (the default of every activity). `layers` are its key layers, by name or by
 * activity id for an activity's own; `layerSlot` the RF slot whose layer it shares instead of
 * keeping its own. `POST /api/remote-mapping-save` stores the object as it is, so fields this app
 * does not edit are sent back unchanged.
 */
export interface BtRemoteMap {
  keyboard?: { source: string; targets: Record<string, string> };
  remote?: { name?: string; bdaddr?: string; [key: string]: unknown };
  activities?: Record<string, Record<string, BtKeyBinding>>;
  layers?: Record<string, Record<string, BtKeyBinding | null>>;
  layerSlot?: number;
  [key: string]: unknown;
}

export interface RfBattery {
  percent: number;
  charging: boolean;
  voltage_mv: number;
  reported_at: number | null;
  restored: boolean;
}

export interface RfLink {
  frames_rx: number;
  acked_sent: number;
  acked_ok: number;
  retries: number;
  naks: number;
  key_events: number;
  key_events_lost: number;
  key_lost_press: number;
  key_lost_release: number;
  key_lost_other: number;
  /** Seconds since the last frame from the remote, `-1` before the first. */
  last_seen_s: number;
}

/**
 * The RF firmware update (docs/API.md 7.5, `GET /api/rf/ota-status`). `status`: 0 idle, 3
 * downloading and checking the image, 1 sending (`in_progress`), 2 sent and installing, -1 failed.
 */
export interface RfOtaState {
  in_progress: boolean;
  slot: number;
  status: -1 | 0 | 1 | 2 | 3;
  sent_bytes: number;
  total_bytes: number;
  sent_chunks: number;
  total_chunks: number;
  error: string;
  /** `static` or `shared`, empty before one is chosen; left out by older Hubs. */
  image?: string;
}

/** One CC2544 remote slot (docs/API.md 7.1). A slot without a remote has `active: false`. */
export interface RfSlot {
  slot: number;
  name?: string;
  model?: string;
  model_name?: string | null;
  skin?: number | null;
  equad_id?: number | null;
  has_screen?: boolean;
  gestures?: boolean;
  /** The remote sends IR from its own emitter ("RF remote" output, port bit 0x80). */
  ir_tx?: boolean;
  /** The remote learns IR codes (Settings > System > Learn infrared). */
  ir_rx?: boolean;
  device_icons?: boolean;
  supports_ota?: boolean;
  active: boolean;
  in_sync?: boolean;
  address?: string;
  rf_address?: string;
  sw_version?: string;
  remote_id?: string;
  config_version?: number;
  battery?: RfBattery;
  link?: RfLink;
  ota_available?: boolean;
  ota_sent?: string | null;
  /** Older than 2.4.0: updated once over USB, never offered an RF update. */
  needs_usb?: boolean;
  /** The Hub's remote image needs the Linux 6.18 system and this remote runs its original kernel:
   *  switched over USB first, never offered an RF update. */
  needs_kernel6?: boolean;
  /** The remote plugin (app) API the remote runs, 0 = none (docs/REMOTE_PLUGINS.md); left out by
   *  older Hubs. */
  plugin_api?: number;
  /** The theme package API the remote runs, 0 = none: only Linux 6.18 remotes take themes. */
  theme_api?: number;
}

/** What a push would bring the remotes, one entry per thing: data, which the app puts into words. */
export interface RfPendingChange {
  /** `device`, `ha_device`, `activity`, `remote_settings`, `remote_buttons`, or one yet to come. */
  kind: string;
  /** `added`, `changed`, `removed`, or one yet to come. */
  action: string;
  /** A device or an activity. */
  id?: string;
  name?: string;
  /** The remote a `remote_…` change is for, with the settings that differ. */
  slot?: number;
  fields?: string[];
}

/** The `GET /api/rf/status` payload (docs/API.md 7.1), pushed as `rf_status` (10.12). */
export interface RfStatus {
  ok: boolean;
  running: boolean;
  state?: string;
  connected?: boolean;
  fw_version?: string;
  paired?: boolean;
  rf_address?: string;
  hub_rf_address?: string;
  pairing_active?: boolean;
  sync_pending?: boolean;
  sync_pending_slot?: number;
  sync_pending_diff?: string;
  /** Left out by older Hubs, and while the Hub does not know what the remotes have. */
  sync_pending_changes?: RfPendingChange[];
  /** The changes beyond the ones listed. */
  sync_pending_changes_omitted?: number;
  hub_config_version?: number;
  ota?: RfOtaState;
  slots: RfSlot[];
}

export interface RfStatusEvent extends RfStatus, HubEventEnvelope {
  type: 'rf_status';
}

/** `GET /api/services` (docs/API.md 1.6): the RF and Bluetooth services, set and running. */
export interface HubServices {
  ok: boolean;
  rf_enabled: boolean;
  rf_running: boolean;
  bt_enabled: boolean;
  bt_running: boolean;
}

/**
 * A touchscreen remote's stored settings (docs/API.md 7.4): every setting under its camelCase
 * and snake_case names. The app reads and writes the ones `remote-config.ts` knows and sends
 * the others back unchanged, since a `POST` replaces the whole file.
 */
export type RfRemoteConfig = Record<string, unknown>;

/** docs/API.md 10.13a. */
export interface MqttStatus {
  ok?: boolean;
  enabled: boolean;
  connected: boolean;
  /** Empty while MQTT is disabled. */
  broker: string;
  port: number;
  baseTopic: string;
  haDiscovery: boolean;
  v2?: boolean;
}

export interface MqttStatusEvent extends MqttStatus, HubEventEnvelope {
  type: 'mqtt_status';
}

/** docs/API.md 12.6. */
export interface HaBridgeEvent extends HaBridgeStatus, HubEventEnvelope {
  type: 'ha_bridge';
}

/** docs/API.md 10.13b. `timings` are signed microseconds of one frame. */
export interface IrReceivedEvent extends HubEventEnvelope {
  type: 'ir_received';
  /** Measured carrier in Hz, `null` when there were too few pulses to measure it. */
  modulation: number | null;
  timings: number[];
}

/** docs/API.md 10.13c. `ir_capture_error` is present only while the receiver has a problem. */
export interface IrCaptureEvent extends HubEventEnvelope {
  type: 'ir_capture';
  ir_capture: boolean;
  ir_capture_error?: string;
}

/** docs/API.md 10.13e: why the sleep timer changed. */
export type SleepTimerReason = 'started' | 'cancelled' | 'activity_changed' | 'warning' | 'expired';

/**
 * docs/API.md 10.13e. Same state as `GET /api/sleep-timer`, also carried by the snapshot;
 * `reason` is absent when the state comes from the snapshot rather than a change.
 */
export interface SleepTimerEvent extends SleepTimerState, HubEventEnvelope {
  type: 'sleep_timer';
}

/**
 * One device's state (docs/API.md 13.5), listed only for a device whose `stateSource` is not
 * `assumed`. The display fields are null or left out when the source cannot read them.
 */
export interface DeviceStateEntry {
  device: string;
  source: 'bt_link' | 'probe' | 'ha' | 'plugin' | (string & {});
  /** False when the source cannot see the device: `power` is then `unknown`. */
  available: boolean;
  power: 'on' | 'off' | 'unknown';
  input: string | null;
  /** 0 to 1. */
  volume?: number | null;
  muted?: boolean | null;
  playing?: 'playing' | 'paused' | 'idle' | null;
  app?: string | null;
  /** 0 to 1: brightness, position or speed. */
  level?: number | null;
  /** 0 to 1: a light's white, warmest to coldest (docs/API.md 13.4, capability `ha_light_color`). */
  color_temp?: number | null;
  /** 0 to 1: a light's colour, 0 to 360 degrees. */
  hue?: number | null;
  /**
   * A thermostat's mode and fan speed, texts of its own `select` commands, and the temperature it
   * measures, in the unit of its target (docs/API.md 13.4, capability `ha_climate`).
   */
  mode?: string | null;
  fan_mode?: string | null;
  temperature?: number | null;
  /** Optional media metadata (docs/API.md 13.4, capability `device_state_media`). */
  title?: string | null;
  artist?: string | null;
  album?: string | null;
  /** Playback position in seconds as of `elapsedAt`. */
  elapsed?: number | null;
  /** Hub wall clock in ms when `elapsed` was reported; null when `elapsed` is null or clock unset. */
  elapsedAt?: number | null;
  /** Total media duration in seconds, or null for live streams/radio. */
  duration?: number | null;
  /** Hub clock, seconds; null while the clock is not set. */
  since: number | null;
  age: number | null;
  /** State of single commands by name (docs/API.md 13.4, capability `device_state_commands`). */
  commands?: Record<string, { power: 'on' | 'off' | 'unknown'; level: number | null }>;
}

/** docs/API.md 10.13f: a device that left the list of devices with a state. */
export interface DeviceStateRemoved {
  device: string;
  removed: true;
}

/** docs/API.md 10.13f. `devices` holds only the entries that changed, each whole. */
export interface DeviceStateEvent extends HubEventEnvelope {
  type: 'device_state';
  devices: Array<DeviceStateEntry | DeviceStateRemoved>;
}

/** The pushed messages this client routes (docs/API.md 10.8 to 10.13f). */
export interface HubEventMap {
  activity_state: ActivityStateEvent;
  activity_progress: ActivityProgressEvent;
  config_changed: ConfigChangedEvent;
  button: ButtonEvent;
  update_state: UpdateStateEvent;
  sleep_timer: SleepTimerEvent;
  bt_status: BtStatusEvent;
  rf_status: RfStatusEvent;
  mqtt_status: MqttStatusEvent;
  ha_bridge: HaBridgeEvent;
  ir_received: IrReceivedEvent;
  ir_capture: IrCaptureEvent;
  device_state: DeviceStateEvent;
}

export const HUB_EVENT_NAMES = [
  'activity_state',
  'activity_progress',
  'config_changed',
  'button',
  'update_state',
  'sleep_timer',
  'bt_status',
  'rf_status',
  'mqtt_status',
  'ha_bridge',
  'ir_received',
  'ir_capture',
  'device_state',
] as const;

export type HubEventName = keyof HubEventMap;

export type HubEvent = HubEventMap[HubEventName];

/** The `hub` object of the snapshot (docs/API.md 10.14). */
export interface SnapshotHub {
  hub_name: string;
  hub_id: string;
  version: string;
  api_version: number;
  capabilities: string[];
  /** The Hub's IR outputs: 3, or 7 on a Hub Pro 2400 (docs/API.md 1.2); left out by older firmware. */
  ir_outputs?: number;
  legacy_enabled: boolean;
  mdns_enabled: boolean;
  /** `null` while the Hub clock is not set yet. */
  boot_time: number | null;
  ir_capture: boolean;
  ir_capture_error?: string;
  updating: boolean;
  update_state: UpdateStateName;
  update_run?: string;
  update_target?: string;
  update_error?: string;
  auth_enabled: boolean;
  uptime_sec: number;
  firmware?: string;
  commit?: string;
}

/** docs/API.md 10.13e, carried by the snapshot. */
export interface SleepTimerState {
  active: boolean;
  activity: string | null;
  minutes: number | null;
  endsAt: number | null;
  remainingS: number | null;
  reason?: SleepTimerReason;
}

/**
 * The first frame after the upgrade and the reply to `get_snapshot` (docs/API.md 10.14).
 * `seq` is the bus sequence at the time of the snapshot, so a client can tell whether it missed
 * events while disconnected.
 */
export interface HubSnapshot extends HubEventEnvelope {
  type: 'snapshot';
  msgId?: number;
  hub: SnapshotHub;
  activity_state: ActivityStateEvent | null;
  bt_status: BtStatusEvent | null;
  rf_status: RfStatusEvent | null;
  mqtt_status: MqttStatusEvent | null;
  /** The Home Assistant bridge status (docs/API.md 12.6, 10.14); left out by older firmware. */
  ha_bridge?: HaBridgeStatus | null;
  config: { files: Partial<Record<ConfigFileName, number>> };
  sleep_timer?: SleepTimerState | null;
  /** Every device state entry; left out by a Hub without the `device_state` capability. */
  device_state?: DeviceStateEntry[];
  seq: number;
  ts: number;
}

/** docs/API.md 1.1. */
export interface HealthResponse {
  status: string;
  service: string;
  version?: string;
  min_app_version?: string;
}

/** docs/API.md 1.2. Only the fields the UI reads are declared; the Hub also sends more. */
export interface HubStatus {
  mem_total_kb?: number;
  ok: boolean;
  hub_name: string;
  hub_id: string;
  version: string;
  firmware?: string;
  commit?: string;
  api_version: number;
  capabilities: string[];
  ir_outputs?: number;
  legacy_enabled: boolean;
  mdns_enabled: boolean;
  boot_time: number | null;
  ir_capture: boolean;
  ir_capture_error?: string;
  updating: boolean;
  update_state: UpdateStateName;
  update_run?: string;
  update_target?: string;
  update_error?: string;
  activity: string;
  state: ActivityStateCode;
  busy: boolean;
  sending?: boolean;
  auth_enabled: boolean;
  role?: UserRole;
  user?: string;
  uptime_sec: number;
  /** Size and free space of the `/data` flash partition, in KB. */
  total_kb: number;
  free_kb: number;
  /** The same for `/cache`; both 0 when `/cache` is on the data file system. */
  cache_total_kb: number;
  cache_free_kb: number;
}

/** docs/API.md 1.9 (`GET` and `POST /api/settings`). */
export interface HubSettings {
  ok: boolean;
  hub_name: string;
  /** The running daemon's state, never stored: the Hub always starts with it off. */
  dry_run: boolean;
  ntp_server: string;
  timezone: string;
  led_mode: string;
  led_ack?: boolean;
  /** The front light is off from led_night_start to led_night_end, local time (docs/HUB_LED.md);
   * absent from an older Hub. */
  led_night_enabled?: boolean;
  /** "HH:MM" */
  led_night_start?: string;
  /** "HH:MM" */
  led_night_end?: string;
  /** Read only: the night window keeps the light off now. */
  led_night_now?: boolean;
  mdns_enabled: boolean;
  legacy_enabled: boolean;
  update_repo: string;
  update_repo_default: string;
  /** The Hub checks for a new release by itself every day; absent from an older Hub. */
  auto_update_check?: boolean;
}

/** The connection of an HTTP or TCP device (docs/API.md 3.9): the device's own fields, or a combined device's `http` or `tcp`. */
export type NetConnection = Pick<
  Device,
  | 'netHost'
  | 'netPort'
  | 'netTls'
  | 'netTlsVerify'
  | 'netTimeoutMs'
  | 'tcpCloseDelayMs'
  | 'httpHeaders'
  | 'httpAuthType'
  | 'httpUser'
  | 'hasHttpPassword'
  | 'hasHttpToken'
>;

/**
 * A connection as a save sends it (docs/API.md 3.9): its fields, and a password or token that
 * replaces the stored one; left out, the Hub keeps it while the host, port and TLS stay the same.
 */
export type NetConnectionSave = Omit<NetConnection, 'hasHttpPassword' | 'hasHttpToken'> & {
  httpPassword?: string;
  httpToken?: string;
};

export interface HttpHeader {
  name: string;
  value: string;
}

export type CommandClass = 'auto' | 'repeatable' | 'fire_once';

export interface MacroStep {
  type: 'command' | 'delay';
  command?: string;
  commandId?: string;
  transport?: string;
  plugin?: string;
  hold?: number;
  delay?: number;
  stopOnError?: boolean;
}

export interface RemoteBindingAction {
  type?: string;
  action?: string;
  deviceId?: string;
  targetDevice?: string;
  command?: string;
  commandId?: string;
  transport?: string;
  plugin?: string;
  activityId?: string;
  targetActivity?: string;
  minutes?: number;
  layer?: string;
  on?: { deviceId?: string; command?: string; value?: number | string };
  off?: { deviceId?: string; command?: string; value?: number | string };
  script?: string;
  /**
   * The fixed value of a Home Assistant slider or select (docs/API.md 12.4), set by the editors'
   * value field (`HaValueField`). It is its command's only: a binding to another command takes
   * the field's value, never this one (on a combined device, the same one of a name on two
   * transports is the same command).
   */
  value?: number | string;
}

export interface RemoteKeyBinding extends RemoteBindingAction {
  confirm?: boolean;
  label?: string;
  longPress?: RemoteBindingAction;
  doublePress?: RemoteBindingAction;
  longPressMs?: number;
  doublePressMs?: number;
}

/** An on-screen button or favourite: a binding with how the remote draws it (docs/API.md 7.6). */
export interface RemoteScreenButton extends RemoteKeyBinding {
  icon?: string;
  /** `half` or `third`, or a percentage; anything else is the full width. */
  width?: string | number;
  /** No label when the button has an icon. */
  iconOnly?: boolean;
}

/** A page of hard keys by key name, with the page's on-screen buttons. */
export type RemoteKeyPage = Record<string, unknown> & { screen_buttons?: RemoteScreenButton[] };

export interface RemoteSlotMap {
  remote?: unknown;
  activities: Record<string, RemoteKeyPage & { favorites?: RemoteScreenButton[] }>;
  devices?: Record<string, RemoteKeyPage>;
  layers?: Record<string, Record<string, RemoteKeyBinding>>;
  [key: string]: unknown;
}

export interface RemoteSlotConfig {
  keyAckEnabled?: boolean;
  key_ack?: number;
  longPressMs?: number;
  long_press_ms?: number;
  doublePressMs?: number;
  double_press_ms?: number;
  no_screen?: number;
  noScreen?: boolean;
  model?: string;
  [key: string]: unknown;
}

/**
 * One device command (docs/API.md 3.1 and 3.4). Infrared commands carry `port` and `repeats`;
 * HTTP/TCP commands carry the `http*`/`tcp*` fields instead; plugin commands may carry an
 * infrared fallback (`irKeyCode` and `irWhen`, docs/API.md 3.2).
 */
export interface DeviceCommand {
  name: string;
  id?: number | string;
  keyCode?: string;
  raw?: string;
  port?: number;
  repeats?: number;
  icon?: string;
  transport?: string;
  plugin?: string;
  commandClass?: CommandClass;
  macroSteps?: MacroStep[];
  isMacro?: boolean;
  httpMethod?: string;
  httpPath?: string;
  httpBody?: string;
  httpContentType?: string;
  httpHeaders?: HttpHeader[];
  tcpPayload?: string;
  tcpFormat?: string;
  irKeyCode?: string;
  irWhen?: string;
  /**
   * The command's class when it is not the one its name gives (docs/ACTIVITY_FSM_DESIGN.md
   * section 6), such as `input` for a scene of a Home Assistant device.
   */
  class?: string;
  /** A Home Assistant command's text for the UIs (docs/API.md 12.2). */
  label?: string;
  /** A Home Assistant command's control: `button`, `switch`, `slider` or `select` (12.2). */
  kind?: string;
  /** A `select` command's choices (12.2). */
  options?: string[];
  /**
   * What 0 and 1 of a `slider` stand for (12.2): a thermostat's target, in steps of `step`, or a
   * light's white in kelvin, without `step` and `unit`.
   */
  range?: number[];
  step?: number;
  unit?: string;
  /**
   * A Home Assistant device's command: its `key`. A Combined device's `ha` command (3.10): the
   * `HomeAssistant` device and command key it points at.
   */
  ha?: { device?: string; key?: string; exported?: boolean };
  [key: string]: unknown;
}

/**
 * One device (docs/API.md 3.1). The kind-specific fields are optional because a device only has
 * the ones of its transport (infrared, Bluetooth, MQTT, HTTP/TCP, plugin or combined).
 */
/**
 * One of a device's inputs (docs/API.md 3.2): its name, and the device's command that selects it.
 * One without a command is reached through the device's `inputSwitching`. A `HomeAssistant`
 * device's come from its input select (12.2), each with that select command.
 */
export interface DeviceInput {
  name: string;
  command?: string;
}

export interface Device {
  id: string;
  name: string;
  type: string;
  /** Its inputs, when it has a list (capability `device_inputs`). */
  inputs?: DeviceInput[];
  /** How the inputs without a command are reached: the device's menu (docs/API.md 4.6a). */
  inputSwitching?: Record<string, unknown> | null;
  manufacturer?: string;
  model?: string;
  icon?: string;
  controlPort?: number;
  interDeviceDelay?: number;
  interKeyDelay?: number;
  holdInterKeyDelay?: number;
  defaultInterDeviceDelay?: number;
  powerOnDelay?: number;
  pressMinRepeats?: number;
  /** A held infrared key steps once per hold of the remote instead of streaming (docs/API.md 3.2). */
  repeatPerHold?: boolean;
  isPowerAlwaysOn?: boolean;
  hideOnRemote?: boolean;
  hideInDevicesTab?: boolean;
  powerOnSequence?: ActivityStep[];
  powerOffSequence?: ActivityStep[];
  /** `commands` entries are objects on current firmware; the legacy client also accepts names. */
  commands: Array<DeviceCommand | string>;
  bdaddr?: string;
  btHost?: string;
  btAutoReconnect?: number;
  btReconnectDurationSec?: number;
  btReconnectDelaySec?: number;
  btTriggerDeviceId?: string;
  btTriggerCommandName?: string;
  /** Identity the Hub advertises to this host: Device ID SDP record and Bluetooth name (docs/API.md 3.2). */
  btVendorId?: number;
  btProductId?: number;
  btName?: string;
  mqttEnabled?: boolean;
  mqttTopic?: string;
  mqttPulseMs?: number;
  plugin?: string;
  config?: unknown;
  netHost?: string;
  netPort?: number;
  netTls?: boolean;
  netTlsVerify?: 'verify' | 'pin' | 'insecure';
  netTimeoutMs?: number;
  /** TCP: open this long after a command is written, or until the device answers (docs/API.md 3.9). */
  tcpCloseDelayMs?: number;
  httpHeaders?: HttpHeader[];
  httpAuthType?: 'none' | 'basic' | 'bearer';
  httpUser?: string;
  hasHttpPassword?: boolean;
  hasHttpToken?: boolean;
  /** A combined device's HTTP and TCP connections (docs/API.md 3.10). */
  http?: NetConnection;
  tcp?: NetConnection;
  transports?: string[];
  /** A combined device's plugins and each one's `config` (docs/API.md 3.10). */
  plugins?: Record<string, Record<string, unknown>>;
  stateSource?: StateSource;
  stateProbe?: StateProbe;
  /** A Home Assistant device's group, such as `light` or `cover` (docs/API.md 12.3). */
  group?: string;
  [key: string]: unknown;
}

/** How the Hub knows a device's state (docs/API.md 13.1); no source means `assumed`. */
export type StateSource = 'assumed' | 'bt_link' | 'probe' | 'ha' | 'plugin';

/** What a `probe` source connects to (13.3): a TCP port, or an HTTP address it reads. */
export type StateProbe = { host: string; port: number } | { url: string };

/**
 * What still uses a device the Hub refused to delete (docs/API.md 3.3, `409`): an activity and
 * the fields that name the device, a device whose Bluetooth trigger names it, or the keys of a
 * remote's map (a touchscreen slot, or the Bluetooth remote) counted per section.
 */
export type DeviceUser =
  | { type: 'activity'; id: string; name?: string; fields?: string[] }
  | { type: 'device'; id: string; name?: string; field?: string }
  | {
      type: 'remote_map' | 'bt_remote_map';
      slot?: number;
      count: number;
      keys?: string[];
      groups?: DeviceUserGroup[];
    };

/** The keys of one section of a remote map that use the device. */
export interface DeviceUserGroup {
  type: 'activity' | 'device_page' | 'no_activity' | 'other' | (string & {});
  id?: string;
  name?: string;
  count: number;
}

/** docs/API.md 3.1. */
export interface Inventory {
  devices: Device[];
}

/**
 * One activity step (docs/API.md 4.6). `Command`, `BTCommand`, `Delay` and `Switched` are the
 * stored types; the Hub accepts the longer list of names in a request and stores them in this form.
 * Fields this client does not know are kept as they came.
 */
export interface ActivityStep {
  id?: number;
  type: 'Command' | 'BTCommand' | 'Delay' | 'Switched' | 'If' | (string & {});
  deviceId?: string;
  command?: string;
  /** The command among several of the same name (a combined device), with its transport. */
  commandId?: string;
  transport?: string;
  /** The plugin of a command two plugins of the device share. */
  plugin?: string;
  /** Milliseconds after the step; 0 to 120000. */
  delay?: number;
  /** Milliseconds an infrared or Bluetooth key is held, 0 to 10000. */
  hold?: number;
  /** When the step is over; `verified` waits until the device state shows `verify`. */
  complete?: 'sent' | 'acked' | 'timed' | 'verified' | (string & {});
  verify?: StepVerify;
  /** What a failure does; left out, it is reported and the sequence goes on. */
  on_fail?: 'retry' | 'ask' | 'abort' | (string & {});
  /** The condition of an `If` step (docs/API.md 4.6c), and the branch that runs when it is unknown. */
  when?: StepCondition;
  on_unknown?: 'then' | 'else' | (string & {});
  /** The branches of an `If` step. */
  then?: ActivityStep[];
  else?: ActivityStep[];
  order?: number;
  [key: string]: unknown;
}

/**
 * The condition of an `If` step (docs/API.md 4.6c): one state of a device, or a group (`all`, `any`,
 * `not`) with no field beside it.
 */
export interface StepCondition {
  deviceId?: string;
  is?: 'on' | 'off' | 'input' | 'available' | 'link_up' | (string & {});
  /** With `input` only: the name of one of the device's `inputs`. */
  value?: string;
  /** `start`: the state when the switch began; left out, the state now. */
  at?: 'start' | (string & {});
  /** How long to wait for a state that is not known yet, 0 to 30000; not with `at`. */
  wait_ms?: number;
  /** Take what the Hub believes from the commands it sent when the state is not known. */
  assumed?: boolean;
  all?: StepCondition[];
  any?: StepCondition[];
  not?: StepCondition;
}

/** What the device state has to show for a `verified` step (docs/API.md 4.6). */
export interface StepVerify {
  condition: 'on' | 'off' | 'link_up' | `input=${string}` | (string & {});
  /** 1000 to 120000, 15000 when left out. */
  timeout_ms?: number;
}

/**
 * A stored sequence. Old configurations hold it as text, one `Type|deviceId|command|delay|hold`
 * line per step (docs/API.md 4.6); the Hub hands it back as it is stored.
 */
export type StoredSequence = ActivityStep[] | string;

/** docs/API.md 4.1 and 4.6. Fields this client does not know are kept as they came. */
export interface Activity {
  id: string;
  name: string;
  type?: string;
  icon?: string;
  order: number;
  isDefault?: boolean;
  deviceIds: string[];
  startSequence: StoredSequence;
  stopSequence: StoredSequence;
  [key: string]: unknown;
}

/** docs/API.md 4.1. `currentId` is `"-1"` when no activity runs. */
export interface ActivitiesResponse {
  activities: Activity[];
  currentId?: string;
  state?: ActivityStateCode;
}

/** docs/API.md 10.3 (`send_command` / `ir_send`). */
export interface SendCommandRequest {
  deviceId: string;
  /** One command name or a list of up to 32. */
  command: string | string[];
  cmdAction?: 'tap' | 'press' | 'hold' | 'release';
  num_repeats?: number;
  delay_secs?: number;
  hold_secs?: number;
  /** A person's press; the Hub drops it when it would go out late (docs/API.md 5.1). */
  live?: boolean;
}

/** docs/API.md 4.3 (`POST /api/activity`). */
export interface StartActivityRequest {
  activity?: string;
  id?: string;
  dry_run?: boolean;
}

/** docs/API.md 4.3 and 4.4. */
export interface ActivityTransitionResponse {
  success: true;
  state: 'starting' | 'stopping' | 'queued';
}

/** An `ack` frame (docs/API.md 10). A failed one also carries `code` and `error`. */
export interface HubAck {
  type: 'ack';
  action: string;
  ok: boolean;
  msgId?: number;
  code?: number;
  error?: string;
  state?: 'started' | 'starting' | 'stopping' | 'queued';
  commandsCancelled?: number;
  [key: string]: unknown;
}

/** docs/API.md 10.1. */
export interface HubPong {
  type: 'pong';
  msgId?: number;
  activity: string;
  state: ActivityStateCode;
}

/** docs/API.md 1.5 `GET /api/kernel-packages`: one driver package of the running system. */
export interface KernelPackage {
  name: string;
  installed: boolean;
  /** The Hub uses it and it is missing. */
  needed: boolean;
  /** The Hub cannot do without it (the data on a stick, the adapter switch on): not removable. */
  used?: boolean;
  reason?: 'usb-data' | 'adapter';
  /** With `reason: 'adapter'`: the adapter's driver. */
  driver?: string;
  /** Installed after the boot found the adapter: taken at the next restart. */
  restart_needed?: boolean;
}

/** The update channel kinds of docs/API.md 2.2 and 2.4. */
export type UpdateChannelKind = 'stable' | 'beta' | 'nightly' | 'pr' | 'branch';

/** The channel fields of `GET /api/update-status` and of `POST /api/update-channel` (2.2). */
export interface UpdateChannelState {
  channel: UpdateChannelKind;
  /** `stable`, `beta`, `nightly`, `pr:317` or `branch:fix-x`. */
  channel_value: string;
  channel_pr: number | null;
  channel_branch: string | null;
}

/** docs/API.md 2.1 `update_rolled_back`. */
export interface RolledBackUpdate {
  /** The version that did not work. */
  version: string;
  /** The version that runs again. */
  to: string;
  /**
   * `hub_daemon`, `hub_rf`, `hub_btstack`, `restarts`, `starts` or `files`; a newer Hub may add
   * some.
   */
  reason: string;
}

/** docs/API.md 2.1 `build`: the build this firmware is, set when it was compiled. */
export interface InstalledBuild {
  kind: 'release' | 'nightly' | 'pr' | 'branch';
  /** A development build: its version has a fourth field. */
  dev: boolean;
  pr: number | null;
  branch: string | null;
  commit: string;
  version: string;
}

/**
 * docs/API.md 2.1 `GET /api/update-status`. Every field is optional: a Hub from before a field
 * leaves it out, and the update follow only needs the state.
 */
export interface HubUpdateStatus extends Partial<UpdateChannelState> {
  update_state?: UpdateStateName;
  /** With `failed`: the first error line, untranslated. */
  update_error?: string;
  /** While `running`: the last line of the update's output, untranslated. */
  update_step?: string;
  update_run?: string;
  /** While `restarting`: the version installed. */
  update_target?: string;
  /** The Hub went back from an update by itself; until an update succeeds. */
  update_rolled_back?: RolledBackUpdate;
  updating?: boolean;
  current_version?: string;
  /** The release the update source offers, with a leading `v`. */
  remote_version?: string;
  commit?: string;
  build_time?: string;
  /** The Logitech base firmware, or the Linux 6.18 kernel on that system. */
  fw_version?: string;
  /** The RF receiver chip and the Bluetooth stack, as the Hub names them. */
  rf_version?: string;
  bt_version?: string;
  /** The Hub's answer to "is there an update", the way back from a development build included. */
  update_available?: boolean;
  /**
   * When the last check got an answer (Unix seconds); null when none did since the Hub started.
   * Absent from a Hub older than its own daily check.
   */
  last_check?: number | null;
  /** The kernel partition holds no bootable kernel after a failed update. */
  kernel_incomplete?: boolean;
  /** False when `remote_version` installs with the release bundle only. */
  ota_installable?: boolean;
  release_url?: string;
  /** The next major release, installed with the release bundle only; `""` when none. */
  next_major_version?: string;
  dev_channel_available?: boolean;
  dev_channel_allowed?: boolean;
  dev_channel_refusal?: string | null;
  build?: InstalledBuild;
}

/** docs/API.md 2.2 `POST /api/update-check`. */
export interface UpdateCheckResult {
  ok: boolean;
  current_version: string;
  remote_version: string;
  /** The Hub's own summary, untranslated. */
  message: string;
  update_available: boolean;
}

/** docs/API.md 2.4 `GET /api/update-dev-builds`: one published development build. */
export interface DevBuild {
  kind: 'nightly' | 'pr' | 'branch';
  /** The channel value that follows it: `nightly`, `pr:317` or `branch:fix-x`. */
  channel: string;
  pr: number | null;
  folder: string | null;
  branch: string | null;
  /** Text from anyone: shown as text only. */
  title: string | null;
  version: string;
  sha: string | null;
  built_at: string | null;
  size: number | null;
  installed: boolean;
  selected: boolean;
}

export interface DevBuildList {
  ok: boolean;
  platform: string;
  builds: DevBuild[];
}

export interface HubCapabilities {
  ir_tx: boolean;
  ir_rx: boolean;
  rf: boolean;
  bt: boolean;
}

/** docs/API.md 1.3 `GET /api/system-info`; only the fields the UI reads. */
export interface SystemInfo {
  ok: boolean;
  platform?: string;
  capabilities?: HubCapabilities;
  /** Formatted by the Hub: `1d 4h 12m (101520s)`. */
  uptime: string;
  /** `/proc/loadavg` as it is. */
  loadavg: string;
  /** `/proc/version` as it is. */
  kernel: string;
  firmware: string;
  version: string;
  commit: string;
  build_time: string;
  mem_total_kb: number;
  mem_free_kb: number;
  mem_available_kb: number;
  zram_available: boolean;
  swap_total_kb: number;
  swap_free_kb: number;
  swap_used_kb: number;
  log_level: LogLevel;
  /** The interface counters (`/proc/net/dev`) and the routing table (`/proc/net/route`) as text. */
  network_details?: string;
}

/** docs/API.md 1.4 `GET /api/disk-space`. */
export interface DiskSpace {
  ok: boolean;
  total_kb: number;
  free_kb: number;
  used_kb: number;
  cache_total_kb: number;
  cache_free_kb: number;
  cache_used_kb: number;
  /** `/cache` is on the data file system: its space is in the data figures already. */
  cache_shared?: boolean;
}

/** docs/API.md 1.6 `GET /api/services`. */
export interface HubServices {
  ok: boolean;
  rf_enabled: boolean;
  rf_running: boolean;
  bt_enabled: boolean;
  bt_running: boolean;
}

/** The log sources of docs/API.md 1.7. */
export const LOG_SOURCES = ['daemon', 'btstack', 'rf', 'network', 'system'] as const;

export type LogSource = (typeof LOG_SOURCES)[number];

/** docs/API.md 1.7 `GET /api/logs`. */
export interface HubLogs {
  ok: boolean;
  /** The log actually sent: an unknown source gives the daemon's. */
  source: LogSource;
  logs: string;
}

/** docs/API.md 1.7 log levels: errors only, default, developer, debug. */
export type LogLevel = 0 | 1 | 2 | 3;

/** docs/API.md 1.10, the answer of the `log_level` action. */
export interface LogLevelState {
  ok: boolean;
  log_level: LogLevel;
  /** False when hub_rf did not take the level (it reads it when it starts). */
  rf_applied?: boolean;
}

/**
 * The stored Ethernet settings (`ethernet.conf`, docs/API.md 1.5 and 8.3). Only `usb_wifi_setup`
 * when the Hub has no file; `usb_wifi_adapter` only on the Linux 6.18 system.
 */
export interface EthernetConfig {
  eth_enabled?: boolean;
  eth_fallback_wifi?: boolean;
  eth_mode?: 'dhcp' | 'static';
  eth_ip?: string;
  eth_netmask?: string;
  eth_gateway?: string;
  /** One address, or several separated by spaces or commas. */
  eth_dns?: string;
  usb_wifi_setup: boolean;
  usb_wifi_adapter?: boolean;
}

/** A new fixed address the Hub tries, or gave up since it started (docs/API.md 8.3). */
export interface EthernetTrial {
  state: 'trying' | 'reverted';
  ip: string;
  /** With `reverted`. */
  reason?: 'no_answer' | 'in_use' | 'interrupted';
}

/** docs/API.md 1.5 `GET /api/network-status`. */
export interface NetworkStatus {
  ok: boolean;
  /** The interface the Hub is reached on. */
  mode: 'wifi' | 'ethernet';
  ip: string;
  /** Free text: `Wi-Fi`, `Dual (Ethernet Active + Wi-Fi Standby)`… */
  connection_type?: string;
  active_interface?: string;
  netmask?: string;
  gateway?: string;
  mac?: string;
  /** The USB port is a host (an adapter is plugged in), not a device. */
  usb_host_mode?: boolean;
  eth_present?: boolean;
  /** An Ethernet port of the Hub itself rather than a USB adapter. */
  eth_onboard?: boolean;
  eth_carrier?: boolean;
  /** `none` without an adapter. */
  eth_interface?: string;
  eth_ip?: string;
  eth_mask?: string;
  eth_mac?: string;
  wifi_connected?: boolean;
  wifi_interface?: string;
  wifi_ip?: string;
  wifi_mask?: string;
  wifi_mac?: string;
  wifi_ssid?: string;
  /** A USB Wi-Fi adapter is the Hub's Wi-Fi now. */
  wifi_usb_adapter?: boolean;
  /** The stored networks after the Hub's own one, best first; left out by an older Hub. */
  wifi_fallbacks?: string[];
  /** The stored Wi-Fi country (`DE`), `""` for the world default; left out by an older Hub. */
  wifi_country?: string;
  config?: EthernetConfig;
  eth_trial?: EthernetTrial;
  /** The output of `/sbin/ifconfig`, at most 8191 bytes. */
  ifconfig?: string;
}

/** `POST /api/ethernet-save` (docs/API.md 8.3): every field, each time. */
export interface EthernetSaveRequest {
  eth_enabled: boolean;
  eth_fallback_wifi: boolean;
  eth_mode: 'dhcp' | 'static';
  eth_ip: string;
  eth_netmask: string;
  eth_gateway: string;
  eth_dns: string;
  /** Left out: the stored value stays. */
  usb_wifi_setup?: boolean;
  usb_wifi_adapter?: boolean;
  apply?: 'save' | 'apply' | 'reboot';
}

/** The answer of `POST /api/ethernet-save`: the adapter switch on starts a driver install. */
export interface EthernetSaveResponse {
  ok: boolean;
  message?: string;
  package_install?: boolean;
  /** The Hub tries the new fixed address this long, and goes back when nothing reaches it there. */
  trial_seconds?: number;
}

/** One access point of `GET /api/wifi-scan` (docs/API.md 8.2). */
export interface WifiNetwork {
  ssid: string;
  bssid: string;
  /** dBm. */
  signal: number;
  channel: number;
  frequency: number;
  /** `WPA2`, `WPA`, `WEP`, `Open`… */
  security: string;
  flags: string;
}

export interface WifiScanResponse {
  ok: boolean;
  networks: WifiNetwork[];
}

/** `POST /api/wifi-test` and `POST /api/wifi-save` (docs/API.md 8.2). */
export interface WifiRequest {
  ssid: string;
  password: string;
  open: boolean;
  hidden: boolean;
  /** With an empty password: the key stored for this SSID. */
  keep_password: boolean;
  /** A Wi-Fi country tried with the network; left out, the Hub keeps the stored one. */
  country?: string;
}

/** `POST /api/wifi-country` (docs/API.md 8.2): the country set, `""` when cleared. */
export interface WifiCountryResponse {
  ok: true;
  country: string;
}

export interface WifiSaveRequest extends WifiRequest {
  /** `save` writes only; `apply` and `reboot` test the network first. */
  apply: 'save' | 'apply' | 'reboot';
}

/** The stored MQTT settings (`mqtt.json`, docs/API.md 8.1), without the password. */
export interface MqttConfig {
  enabled: boolean;
  host: string;
  port: number;
  username: string;
  baseTopic: string;
  clientId: string;
  discoveryPrefix: string;
  haDiscovery: boolean;
  /** A password is stored: saving with an empty one keeps it. */
  has_password: boolean;
}

/** `GET /api/mqtt-status` (docs/API.md 8.1): `enabled` and `haDiscovery` are only in `config`. */
export interface MqttStatusResponse extends Omit<MqttStatus, 'enabled' | 'haDiscovery'> {
  /** The id a first save stores when it sends none. */
  defaultClientId?: string;
  config?: Partial<MqttConfig>;
}

/** `POST /api/mqtt-save`: a field left out keeps its stored value, an empty password too. */
export type MqttSaveRequest = Partial<Omit<MqttConfig, 'has_password'>> & { password?: string };

/** docs/API.md 1.5 `GET /api/kernel-packages`. `build` is empty on a system without packages. */
export interface KernelPackagesStatus {
  ok: boolean;
  build: string;
  packages: KernelPackage[];
  /** An install or remove runs. */
  busy: boolean;
  failed?: boolean;
  /** The update source holds a newer system: an update installs the package with it. */
  update_required?: boolean;
  message: string;
}

/** A USB disk the Hub sees in USB host mode (docs/API.md 1.5 `GET /api/usb-storage`). */
export interface UsbDisk {
  device: string;
  size_kb: number;
}

/**
 * docs/API.md 1.5 `GET /api/usb-storage`: where the Hub keeps its data and cache. `device`,
 * `total_kb` and `free_kb` describe the stick in `usb` mode; `disks` are listed after a scan.
 */
/** GET /api/usb-boot: the stick system this boot runs ('' from the flash) and the stick's systems. */
export interface UsbBootStatus {
  ok: boolean;
  running: string;
  systems: { name: string; size_kb: number }[];
  /** The system U-Boot-NG boots next; '' for the flash. */
  default: string;
}

export interface UsbStorageStatus {
  ok: boolean;
  mode: 'flash' | 'usb' | 'usb-missing';
  device?: string;
  total_kb?: number;
  free_kb?: number;
  /** The drivers; an older Hub does not report it. */
  package?: 'installed' | 'missing' | 'builtin';
  disks: UsbDisk[];
  busy: boolean;
  failed?: boolean;
  /** The last action could not install the drivers: a software update brings them. */
  update_required?: boolean;
  message: string;
}

/** An account's role (docs/API.md 11.5): `user` runs the remote, `admin` changes the setup. */
export type UserRole = 'admin' | 'user';

/** GET /api/auth/me (docs/API.md 11.6): who the caller is. */
export interface AuthMe {
  ok: boolean;
  auth_enabled: boolean;
  authenticated: boolean;
  username?: string;
  role?: UserRole;
}

/** GET /api/auth/providers (docs/API.md 11.7): a way to log in besides a password. */
export interface AuthProvider {
  id: string;
  label: string;
  login_url: string;
}

/**
 * GET /api/auth/oidc/config (docs/API.md 11.7): the single sign-on settings, without the client
 * secret. `usable`: complete enough to offer; `redirect_uri_hint`: the redirect URI for the
 * address this request reached the Hub at.
 */
export interface OidcConfig {
  ok: boolean;
  enabled: boolean;
  usable: boolean;
  auth_enabled: boolean;
  issuer: string;
  client_id: string;
  has_client_secret: boolean;
  redirect_uri: string;
  scopes: string;
  username_claim: string;
  role_claim: string;
  admin_values: string[];
  user_values: string[];
  label: string;
  redirect_uri_hint?: string;
  warning?: string;
}

/** PUT /api/auth/oidc/config: fields left out keep their value; `client_secret` replaces it. */
export type OidcConfigChange = Partial<
  Omit<
    OidcConfig,
    'ok' | 'usable' | 'auth_enabled' | 'has_client_secret' | 'redirect_uri_hint' | 'warning'
  >
> & { client_secret?: string };

/** POST /api/auth/token (docs/API.md 11.2): a session token, valid for `expires_in` seconds. */
export interface AuthToken {
  ok: boolean;
  access_token: string;
  token_type: 'Bearer';
  expires_in: number;
  username: string;
  role: UserRole;
}

/** A plugin's pairing block (docs/PLUGINS.md, manifest `pairing`; "Pairing Protocol"). */
export interface PluginPairing {
  supported?: boolean;
  /** `pin_display` when left out. */
  type?: 'pin_display' | 'confirm' | 'listen';
  /** True when left out, except for `listen`. */
  requires_host?: boolean;
  timeout_s?: number;
  title?: string;
  /** What the pairing is for, under the device's settings. */
  description?: string;
  button_label?: string;
  instructions?: string;
  host_label?: string;
  prompt?: string;
  pin_length?: number;
}

/** One setting of a plugin's device (docs/PLUGINS.md, `config_fields`). */
export interface PluginConfigField {
  key: string;
  label?: string;
  /** `string` when left out; also `number`, `password` and `boolean`. */
  type?: string;
  placeholder?: string;
  default?: string | number | boolean;
}

/** A command a plugin's device starts with (docs/PLUGINS.md, `default_commands`). */
export interface PluginDefaultCommand {
  name: string;
  keyCode?: string;
  raw?: string;
  transport?: string;
  commandClass?: CommandClass;
  macroSteps?: MacroStep[];
  range?: number[];
  irKeyCode?: string;
  irWhen?: string;
}

/** The device type a plugin adds (docs/PLUGINS.md, manifest `device_definition`). */
export interface PluginDeviceDefinition {
  device_type: string;
  display_name?: string;
  config_fields?: PluginConfigField[];
  default_commands?: PluginDefaultCommand[];
  /** Commands a device of the plugin may add, offered in its catalogue (docs/PLUGINS.md). */
  optional_commands?: PluginDefaultCommand[];
}

/** One field inside a declarative plugin setup schema. */
export interface PluginSetupField {
  key: string;
  label: string;
  type: 'text' | 'number' | 'password' | 'boolean' | 'select';
  description?: string;
  placeholder?: string;
  default?: string | number | boolean;
  options?: { value: string; label: string }[];
}

/** One action button inside a declarative plugin setup schema. */
export interface PluginSetupAction {
  id: string;
  label: string;
  primary?: boolean;
  description?: string;
}

/** One section inside a declarative plugin setup schema. */
export interface PluginSetupSection {
  title?: string;
  description?: string;
  fields?: PluginSetupField[];
  actions?: PluginSetupAction[];
}

/** Declarative JSON setup schema (inline in manifest or browser-fetched). */
export interface PluginSetupSchema {
  version?: number;
  title?: string;
  description?: string;
  init_action?: string;
  sections: PluginSetupSection[];
}

/** Optional `manifest.setup` configuration for a plugin's custom setup page. */
export interface PluginSetup {
  mode?: 'schema' | 'page';
  title?: string;
  schema?: PluginSetupSchema;
  schema_url?: string;
  schema_sha256?: string;
  page?: string;
}

/** Reply of `POST /api/plugins/:id/setup`. */
export interface PluginSetupReply {
  ok: boolean;
  reason?: string;
  data?: Record<string, unknown>;
}

/** An entry of `GET /api/plugins` (payload/source/plugin_mgr.c, `plugin_mgr_get_installed_json`). */
export interface InstalledPlugin {
  id: string;
  name: string;
  version: string;
  description?: string;
  /** Starts with the Hub. */
  enabled: boolean;
  running: boolean;
  /** Stopped on request: the watchdog leaves it stopped (docs/PLUGINS.md, Process Supervisor). */
  stopped: boolean;
  restarts: number;
  /** False: built for another Harmony-NG or platform, so the Hub does not start it. */
  compatible: boolean;
  incompatible_reason?: string;
  pid?: number;
  device_definition?: PluginDeviceDefinition;
  manifest?: { pairing?: PluginPairing; setup?: PluginSetup; homepage?: string; author?: string };
  size_formatted?: string;
}

/** The space on the Hub's plugin storage (`/data`), as `GET /api/plugins` gives it. */
export interface PluginStorage {
  total_bytes: number;
  free_bytes: number;
  used_bytes: number;
  total_formatted: string;
  free_formatted: string;
  used_formatted: string;
  /** Flash headroom reserved during installs/updates (PR #561; defaults to 256 KiB). */
  reserve_bytes?: number;
  /** True on Hubs that hard-link unchanged files during updates (PR #561). */
  reuse_unchanged?: boolean;
  /** Staging batch window in bytes during low-space updates (PR #561). */
  update_window_bytes?: number;
}

/** `GET /api/plugins` (docs/PLUGINS.md, admin only). */
export interface PluginList {
  ok: boolean;
  plugins: InstalledPlugin[];
  storage?: PluginStorage;
}

/** An entry of `GET /api/plugins/marketplace`: a repository's `repository.json` entry, checked. */
export interface MarketplacePlugin {
  id: string;
  name?: string;
  author?: string;
  description?: string;
  /** Its source or documentation. */
  homepage?: string;
  device_definition?: PluginDeviceDefinition;
  /** The repository that lists it. */
  repository?: string;
  /** False for a community repository without a signature (docs/PLUGINS.md, Security). */
  verified?: boolean;
  /** Unpacked plugin size in bytes, optional in repository.json (docs/PLUGINS.md). */
  unpacked_bytes?: number;
  version?: string;
  download_url?: string;
  sha256?: string;
  min_harmony_version?: string;
  compatible?: boolean;
  incompatible_reason?: string;
}

/** `POST /api/plugins/pair`: the plugin's status file (docs/PLUGINS.md, Pairing Protocol). */
export interface PluginPairStatus {
  ok: boolean;
  /** `pin_required`, `listening`, `confirm_on_device`, `waiting`, `done` or `error`. */
  stage?: string;
  message?: string;
  /** What a `listen` or `confirm` pairing learned, for the device's config fields. */
  config?: Record<string, string | number | boolean>;
  timeout_s?: number;
}

/** A password or key of a backup (docs/API.md 9.1): of a whole section, or of a field in one. */
export interface BackupSecret {
  section: string;
  field?: string;
  /** The device, and its command, the field belongs to. */
  id?: string | number;
  name?: string;
  command?: string;
}

/** What a restore did with the passwords and keys of the file and of the Hub. */
export interface RestoredSecrets {
  /** Not in the file, and the Hub kept its own. */
  kept: BackupSecret[];
  /** Not in the file nor on the Hub: to be entered again. */
  missing: BackupSecret[];
  /** Stored before the restore, and gone with what it replaced. */
  removed: BackupSecret[];
}

/** `POST /import` (docs/API.md 9.2). */
export interface ImportResponse {
  ok: boolean;
  message?: string;
  warning?: string;
  /** What the import did with the passwords and keys (docs/API.md 9.2), when it had any to settle. */
  secrets?: RestoredSecrets;
  /** The import turned sign-in on: the accounts and tokens to check (docs/API.md 11.1). */
  auth_enabled?: boolean;
}

/** An account of `GET /api/users` (docs/API.md 11.6). */
export interface HubAccount {
  username: string;
  role: UserRole;
}

/** GET /api/users (docs/API.md 11.6). */
export interface HubAccounts {
  ok: boolean;
  auth_enabled: boolean;
  users: HubAccount[];
}

/** A personal access token of `GET /api/auth/tokens` (docs/API.md 11.3, 11.6): never the token. */
export interface AccessToken {
  id: string;
  name: string;
  role: UserRole;
  /** The account the token acts for and ends with; an admin sees every token's owner. */
  owner?: string;
  /** Unix seconds. */
  created_at?: number;
  last_used_at?: number;
}

/** One key of root's SSH authorized_keys on the Hub (docs/API.md 11.8): never the key data. */
export interface SshKey {
  /** `ssh-ed25519`, `ssh-rsa`, `ecdsa-sha2-nistp256`, ... */
  type: string;
  /** OpenSSH style: `SHA256:` and unpadded base64. */
  fingerprint: string;
  comment: string;
  /** The file's line starts with key options (`command=`, `from=`, ...). */
  options?: boolean;
  /**
   * The Hub's SSH server logs in with it: Ed25519, in the line shape Dropbear reads (no unknown
   * option such as `from=`). Missing on an older Hub: then go by `type`.
   */
  usable?: boolean;
}

/** GET /api/ssh-keys (docs/API.md 11.8). */
export interface SshKeyList {
  ok: boolean;
  /** Adding and removing keys needs sign-in on. */
  auth_enabled: boolean;
  max_keys: number;
  keys: SshKey[];
}

/** POST /api/auth/tokens (docs/API.md 11.3): the only answer that holds the token itself. */
export interface CreatedAccessToken {
  ok: boolean;
  id: string;
  name: string;
  role: UserRole;
  token: string;
}

/**
 * The accounts and tokens to check that a request turning sign-in on answers with (docs/API.md
 * 11.1): whatever is not deleted keeps working.
 */
export interface AccessToCheck {
  users?: HubAccount[];
  tokens?: (AccessToken & { owner_missing?: boolean })[];
  /** The token file could not be read: its tokens are not listed. */
  tokens_unreadable?: boolean;
}

/** POST /api/system-action `auth` (docs/API.md 11.6). */
export interface SignInSwitchReply {
  ok: boolean;
  auth_enabled: boolean;
  /** Only when the request turned sign-in from off to on. */
  to_check?: AccessToCheck;
}

/** Limits for uploaded custom icons (flash defaults or USB-mode overrides). */
export interface CustomIconLimits {
  max_icon_bytes: number;
  max_count: number;
  max_total_bytes: number;
}

/** docs/API.md 1.8 `GET /api/custom-icons`: one uploaded icon entry. */
export interface CustomIconEntry {
  filename: string;
  url: string;
  size: number;
  type?: 'activity' | 'device' | string;
  id?: string;
}

/** docs/API.md 1.8 `GET /api/custom-icons`. `limits` is included by Hubs that expose configurable USB limits. */
export interface CustomIconsResponse {
  ok: boolean;
  icons: CustomIconEntry[];
  limits?: CustomIconLimits;
}

/** docs/API.md 1.8 `POST /api/custom-icons`. */
export interface UploadCustomIconRequest {
  type?: 'activity' | 'device' | 'custom' | string;
  id?: string;
  name?: string;
  image_base64: string;
}

/** docs/API.md 1.8 `POST /api/custom-icons` response. */
export interface UploadCustomIconResponse {
  ok: boolean;
  filename: string;
  url: string;
  size: number;
}

/** docs/API.md 1.8 `DELETE /api/custom-icons` response. */
export interface DeleteCustomIconResponse {
  ok: boolean;
  deleted: string;
}
