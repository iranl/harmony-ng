/**
 * Reactive Hub store for the Svelte 5 UI.
 *
 * It keeps the connection state of docs/UI_DESIGN.md section 9 (connected, connecting after 2 s,
 * unreachable with a retry, unauthorized) and the latest snapshot plus the latest payload of every
 * event the screens consume. All state is written from {@link HubWsClient}; a screen only reads it.
 */
import { HubError, HubHttpClient } from './http';
import { HubWsClient } from './ws';
import { webSocketUrlFromBase } from './wsUrl';
import type { HubWebSocket, HubWsState, ReconnectOptions, VisibilitySource } from './wsTypes';
import {
  applyDeviceStates,
  changedConfigFiles,
  deviceStatesFromSnapshot,
  type DeviceStates,
  type ResyncInfo,
} from './wsProtocol';
import {
  CONFIG_FILE_NAMES,
  type ActivityCurrentState,
  type ActivityProgressEvent,
  type ActivityStateEvent,
  type BtStatusEvent,
  type ButtonEvent,
  type ConfigChangedEvent,
  type ConfigFileName,
  type HubAck,
  type HubEvent,
  type HubSnapshot,
  type IrCaptureEvent,
  type IrReceivedEvent,
  type MqttStatusEvent,
  type RfStatusEvent,
  type SendCommandRequest,
  type SleepTimerEvent,
  type UpdateStateEvent,
} from './types';

export type HubConnectionState = 'connecting' | 'connected' | 'unreachable' | 'unauthorized';

/** The REST calls the store needs; {@link HubHttpClient} implements it. */
export interface HubStoreHttp {
  readonly baseUrl: string;
  readonly token: string | null;
  onTokenChange?(listener: (token: string | null) => void): () => void;
  checkHealth(timeoutMs?: number): Promise<boolean>;
  get<T>(path: string, options?: { timeoutMs?: number }): Promise<T>;
}

export interface HubStoreOptions {
  http?: HubStoreHttp;
  /** Defaults to the active Hub's origin and `/ws` on the page's origin. */
  webSocketUrl?: string | (() => string);
  socketFactory?: (url: string) => HubWebSocket;
  visibility?: VisibilitySource | null;
  /** How long a connection attempt stays silently "connecting" before the amber dot. */
  connectingGraceMs?: number;
  /** Failed health probes before the unreachable banner; the legacy UI used three. */
  unreachableAfter?: number;
  reconnect?: Partial<ReconnectOptions>;
  /** Transition polling period while the socket is down (docs/API.md 4.2). */
  pollIntervalMs?: number;
}

const CONNECTING_GRACE_MS = 2000;
const UNREACHABLE_AFTER = 3;
const TRANSITION_POLL_MS = 2000;

export class HubStore {
  connection = $state<HubConnectionState>('connecting');
  /** True once a connection attempt has lasted 2 s and is still not connected. */
  connectingVisible = $state(false);

  snapshot = $state<HubSnapshot | null>(null);
  activityState = $state<ActivityStateEvent | null>(null);
  activityProgress = $state<ActivityProgressEvent | null>(null);
  configChanged = $state<ConfigChangedEvent | null>(null);
  /**
   * How many `config_changed` events named each file. A reader that kept the count of its last
   * read knows the file changed since, even when events about other files came after. It only
   * grows, across Hub switches too, so a count from before a switch never matches by chance.
   */
  configRevisions = $state.raw<Readonly<Partial<Record<ConfigFileName, number>>>>({});
  lastButton = $state<ButtonEvent | null>(null);
  updateState = $state<UpdateStateEvent | null>(null);
  sleepTimer = $state<SleepTimerEvent | null>(null);
  btStatus = $state<BtStatusEvent | null>(null);
  rfStatus = $state<RfStatusEvent | null>(null);
  mqttStatus = $state<MqttStatusEvent | null>(null);
  irReceived = $state<IrReceivedEvent | null>(null);
  irCapture = $state<IrCaptureEvent | null>(null);
  /** Device states (docs/API.md 13) by device id; empty for a Hub that publishes none. */
  deviceStates = $state.raw<DeviceStates>({});
  lastSeq = $state<number | null>(null);
  /** Number of snapshots that did not follow the last processed sequence (docs/API.md 10.14). */
  resyncCount = $state(0);
  /** Config files whose mtime changed across such a snapshot; refetch them over REST. */
  staleFiles = $state<ConfigFileName[]>([]);

  isConnected = $derived(this.connection === 'connected');
  currentActivityId = $derived(this.activityState?.activity ?? '-1');
  isTransitioning = $derived(this.activityState?.state === 1 || this.activityState?.state === 3);

  private readonly http: HubStoreHttp;
  private ws: HubWsClient;
  private hubBaseUrl: string;
  private hubGeneration = 0;
  private readonly connectingGraceMs: number;
  private readonly unreachableAfter: number;
  private failures = 0;
  private upgradeFailures = 0;
  private socketState: HubWsState = 'idle';
  private disposed = false;
  private resyncPending = false;
  private hubAdopted = false;
  private rejectedFor: { baseUrl: string; token: string | null } | null = null;
  private readonly unsubscribeToken: (() => void) | undefined;
  private graceTimer: ReturnType<typeof setTimeout> | null = null;

  constructor(private readonly options: HubStoreOptions = {}) {
    this.http = options.http ?? new HubHttpClient();
    this.hubBaseUrl = this.http.baseUrl;
    this.connectingGraceMs = options.connectingGraceMs ?? CONNECTING_GRACE_MS;
    this.unreachableAfter = options.unreachableAfter ?? UNREACHABLE_AFTER;

    this.ws = this.createWs();

    this.unsubscribeToken = this.http.onTokenChange?.(() => {
      if (this.hubAdopted && !this.disposed) {
        this.retry();
      }
    });
  }

  private createWs(): HubWsClient {
    const options = this.options;
    const wsUrl = options.webSocketUrl ?? (() => webSocketUrlFromBase(this.http.baseUrl));

    const ws = new HubWsClient({
      url: wsUrl,
      token: () => this.http.token,
      socketFactory: options.socketFactory,
      visibility: options.visibility,
      reconnect: options.reconnect,
      healthCheck: () => this.checkConnectionHealth(),
      onStatus: (state) => this.handleSocketState(state),
      onOpenFailure: () => {
        this.upgradeFailures += 1;
      },
      onSnapshot: (snapshot) => this.applySnapshot(snapshot),
      onSequenceGap: () => this.resyncSnapshot(),
      onResync: (info) => this.applyResync(info),
      onHealthResult: (reachable) => this.handleHealth(reachable),
      transitionPoll: {
        fetch: () => this.http.get<ActivityCurrentState>('/api/activity', { timeoutMs: 3000 }),
        intervalMs: options.pollIntervalMs ?? TRANSITION_POLL_MS,
      },
    });

    ws.on('activity_state', (event) => this.applyEvent(event));
    ws.on('activity_progress', (event) => this.applyEvent(event));
    ws.on('config_changed', (event) => this.applyEvent(event));
    ws.on('button', (event) => this.applyEvent(event));
    ws.on('update_state', (event) => this.applyEvent(event));
    ws.on('sleep_timer', (event) => this.applyEvent(event));
    ws.on('bt_status', (event) => this.applyEvent(event));
    ws.on('rf_status', (event) => this.applyEvent(event));
    ws.on('mqtt_status', (event) => this.applyEvent(event));
    ws.on('ir_received', (event) => this.applyEvent(event));
    ws.on('ir_capture', (event) => this.applyEvent(event));
    ws.on('device_state', (event) => this.applyEvent(event));
    return ws;
  }

  /**
   * The first of start() or retry() adopts the selected Hub as is: the first connection is not a
   * switch and keeps config fresh. A later base URL change is a switch.
   */
  private adoptHubOnce(): void {
    if (this.hubAdopted) return;
    this.hubAdopted = true;
    this.hubBaseUrl = this.http.baseUrl;
  }

  /** Opens the socket and arms the 2 s "connecting" indicator. Call once from the app shell. */
  start(): void {
    if (this.disposed) return;
    this.adoptHubOnce();
    if (this.connection === 'unauthorized' || this.http.baseUrl !== this.hubBaseUrl) {
      this.retry();
      return;
    }
    // Already open on this Hub (a second start(), or start() after retry()): nothing to reopen,
    // and re-arming the indicator would show the amber dot over a live socket.
    if (this.socketState === 'open') return;
    this.beginConnecting();
    this.ws.connect();
  }

  /** Closes the socket and releases the timers; the next {@link getHub} call builds a fresh store. */
  dispose(): void {
    this.disposed = true;
    this.unsubscribeToken?.();
    this.clearGraceTimer();
    this.cancelPendingRefresh();
    this.ws.destroy();
    if (instance === this) instance = null;
  }

  /** The Retry action of the unreachable banner. */
  retry(): void {
    if (this.disposed) return;
    if (!this.hubAdopted) this.adoptHubOnce();
    else if (this.http.baseUrl !== this.hubBaseUrl) this.resetHub();
    if (
      this.connection === 'unauthorized' &&
      this.http.baseUrl === this.rejectedFor?.baseUrl &&
      this.http.token === this.rejectedFor?.token
    )
      return;
    this.ws.disconnect();
    this.upgradeFailures = 0;
    this.socketState = 'closed';
    this.failures = 0;
    this.beginConnecting();
    this.ws.reconnectNow();
  }

  private resetHub(): void {
    this.hubGeneration += 1;
    this.cancelPendingRefresh();
    this.ws.destroy();
    this.hubBaseUrl = this.http.baseUrl;
    this.ws = this.createWs();
    this.clearGraceTimer();
    this.connection = 'connecting';
    this.connectingVisible = false;
    this.snapshot = null;
    this.activityState = null;
    this.activityProgress = null;
    this.configChanged = null;
    this.lastButton = null;
    this.updateState = null;
    this.sleepTimer = null;
    this.btStatus = null;
    this.rfStatus = null;
    this.mqttStatus = null;
    this.irReceived = null;
    this.irCapture = null;
    this.deviceStates = {};
    this.lastSeq = null;
    this.resyncCount = 0;
    this.staleFiles = [...CONFIG_FILE_NAMES];
    this.resyncPending = false;
    this.rejectedFor = null;
  }

  /**
   * Sends device commands over the socket (docs/API.md 10.3): the one route that takes a list,
   * repeats, a delay and a hold, as the MQTT `send_command` topic does. Resolves with the Hub's
   * ack, `ok` false when it refused; rejects when the socket is not open or the ack is late.
   */
  sendCommand(request: SendCommandRequest): Promise<HubAck> {
    return this.ws.request<HubAck>('send_command', { ...request });
  }

  /**
   * Sends one action that answers with an ack (docs/API.md 10), such as the Bluetooth keys, text
   * and mouse of 10.7, which have no REST route. Rejects as {@link sendCommand} does.
   */
  sendAction(action: string, payload: Record<string, unknown> = {}): Promise<HubAck> {
    return this.ws.request<HubAck>(action, payload);
  }

  /**
   * A start or power off the Hub took over REST: followed by polling while the socket is down,
   * since no event will say the transition began.
   */
  expectTransition(): void {
    this.ws.expectTransition();
  }

  /** Called once a screen refetched these config files; they leave {@link staleFiles}. */
  markFresh(files: readonly ConfigFileName[]): void {
    this.staleFiles = this.staleFiles.filter((file) => !files.includes(file));
  }

  private handleSocketState(state: HubWsState): void {
    if (this.disposed || this.connection === 'unauthorized') return;
    this.socketState = state;
    if (state === 'open') {
      this.upgradeFailures = 0;
      this.markConnected();
      return;
    }
    // Once unreachable, automatic attempts keep running in the background but do not replace the
    // banner with the amber dot: only a real open or the Retry action leaves that state.
    if (this.connection === 'unreachable') return;
    if (state === 'connecting' || state === 'closed') this.beginConnecting();
  }

  private resyncSnapshot(): void {
    if (this.resyncPending) return;
    this.resyncPending = true;
    const generation = this.hubGeneration;
    void this.ws
      .request('get_snapshot')
      .catch(() => {
        if (!this.disposed && generation === this.hubGeneration && this.ws.isOpen)
          this.ws.reconnectNow();
      })
      .finally(() => {
        if (generation === this.hubGeneration) this.resyncPending = false;
      });
  }

  private async checkConnectionHealth(): Promise<boolean> {
    const generation = this.hubGeneration;
    const reachable = await this.http.checkHealth();
    if (
      generation !== this.hubGeneration ||
      !reachable ||
      this.upgradeFailures < 2 ||
      this.disposed
    )
      return reachable;
    const token = this.http.token;
    const baseUrl = this.http.baseUrl;
    try {
      await this.http.get('/api/auth/me', { timeoutMs: 3000 });
    } catch (error) {
      if (
        !this.disposed &&
        generation === this.hubGeneration &&
        this.socketState !== 'open' &&
        this.socketState !== 'paused' &&
        this.http.baseUrl === baseUrl &&
        (this.http.token === token || this.http.token === null) &&
        error instanceof HubError &&
        error.kind === 'unauthorized'
      ) {
        this.connection = 'unauthorized';
        this.rejectedFor = { baseUrl, token: this.http.token };
        this.connectingVisible = false;
        this.clearGraceTimer();
        this.ws.disconnect();
      }
    }
    return reachable;
  }

  private handleHealth(reachable: boolean): void {
    if (this.disposed || this.connection === 'unauthorized') return;
    if (reachable) {
      this.failures = 0;
      return;
    }
    // An open socket already proves the Hub answers; a failed probe then only means the health
    // route was busy, not that the Hub is gone.
    if (this.connection === 'connected') return;
    this.failures += 1;
    if (this.failures >= this.unreachableAfter) this.markUnreachable();
  }

  private beginConnecting(): void {
    if (this.connection !== 'connecting') {
      this.connection = 'connecting';
      this.connectingVisible = false;
    }
    // The indicator appears only after the grace period, per docs/UI_DESIGN.md section 9.
    if (this.graceTimer === null && !this.connectingVisible) {
      this.graceTimer = setTimeout(() => {
        this.graceTimer = null;
        if (this.connection === 'connecting') this.connectingVisible = true;
      }, this.connectingGraceMs);
    }
  }

  private markConnected(): void {
    this.clearGraceTimer();
    this.connectingVisible = false;
    this.failures = 0;
    this.connection = 'connected';
  }

  private markUnreachable(): void {
    this.clearGraceTimer();
    this.connectingVisible = false;
    this.connection = 'unreachable';
  }

  private clearGraceTimer(): void {
    if (this.graceTimer !== null) {
      clearTimeout(this.graceTimer);
      this.graceTimer = null;
    }
  }

  private applySnapshot(snapshot: HubSnapshot): void {
    if (this.snapshot) {
      const changed = changedConfigFiles(this.snapshot, snapshot);
      if (changed.length) this.deferRefresh(changed);
    }
    this.snapshot = snapshot;
    this.lastSeq = snapshot.seq ?? null;
    this.activityState = snapshot.activity_state;
    this.btStatus = snapshot.bt_status;
    this.rfStatus = snapshot.rf_status;
    this.mqttStatus = snapshot.mqtt_status;
    this.deviceStates = deviceStatesFromSnapshot(snapshot);
    if (snapshot.activity_state?.state !== 1 && snapshot.activity_state?.state !== 3) {
      this.activityProgress = null;
    }
    this.sleepTimer = null;
    this.irCapture = null;
    this.updateState = null;
    // The snapshot carries the sleep timer state (docs/API.md 10.13e, 10.14); it has no reason.
    if (snapshot.sleep_timer) {
      this.sleepTimer = { type: 'sleep_timer', ...snapshot.sleep_timer };
    }
    // The snapshot carries the current capture mode in its hub object (docs/API.md 10.13c, 10.14).
    if (snapshot.hub) {
      const { updating, update_state, update_run, update_target, update_error } = snapshot.hub;
      this.updateState = {
        type: 'update_state',
        updating,
        update_state,
        update_run,
        update_target,
        update_error,
      };
      const capture: IrCaptureEvent = {
        type: 'ir_capture',
        ir_capture: snapshot.hub.ir_capture,
      };
      if (snapshot.hub.ir_capture_error) {
        capture.ir_capture_error = snapshot.hub.ir_capture_error;
      }
      this.irCapture = capture;
    }
  }

  private applyResync(info: ResyncInfo): void {
    this.resyncCount += 1;
    // A restarted daemon may have rewritten any file, so none of them can be trusted.
    const changed =
      info.reason === 'restart' ? [...CONFIG_FILE_NAMES, ...info.changedFiles] : info.changedFiles;
    this.deferRefresh(changed);
  }

  // Delay only file reloads. Live feedback, session changes and activity state
  // must continue while a field has focus. Merge files but count every event.
  private pendingFiles: ConfigFileName[] = [];
  private pendingEvent?: ConfigChangedEvent;
  private pendingRevisions: Partial<Record<ConfigFileName, number>> = {};
  private refreshTimer?: ReturnType<typeof setTimeout>;

  private cancelPendingRefresh() {
    clearTimeout(this.refreshTimer);
    this.refreshTimer = undefined;
    this.pendingEvent = undefined;
    this.pendingFiles = [];
    this.pendingRevisions = {};
  }

  private deferRefresh(files: readonly ConfigFileName[], event?: ConfigChangedEvent) {
    if (event) {
      this.pendingEvent = event;
      for (const file of files)
        this.pendingRevisions[file] = (this.pendingRevisions[file] ?? 0) + 1;
    } else
      for (const file of files) if (!this.pendingFiles.includes(file)) this.pendingFiles.push(file);
    if (this.refreshTimer !== undefined) return;
    this.flushRefresh();
  }

  private flushRefresh() {
    if (
      typeof document !== 'undefined' &&
      document.activeElement?.matches(
        'input:not([type=button]):not([type=submit]):not([type=checkbox]):not([type=radio]), textarea, select, [contenteditable=true]',
      )
    ) {
      this.refreshTimer = setTimeout(() => this.flushRefresh(), 150);
      return;
    }
    if (this.pendingFiles.length)
      this.staleFiles = [
        ...this.staleFiles,
        ...this.pendingFiles.filter((f) => !this.staleFiles.includes(f)),
      ];
    if (this.pendingEvent) {
      const files = Object.keys(this.pendingRevisions) as ConfigFileName[];
      const revisions = { ...this.configRevisions };
      for (const file of files)
        revisions[file] = (revisions[file] ?? 0) + (this.pendingRevisions[file] ?? 0);
      this.configChanged = { ...this.pendingEvent, files };
      this.configRevisions = revisions;
    }
    this.cancelPendingRefresh();
  }

  private applyEvent(event: HubEvent): void {
    if (typeof event.seq === 'number') this.lastSeq = event.seq;

    switch (event.type) {
      case 'activity_state':
        this.activityState = event;
        // A new orchestrator state invalidates the step progress of the previous transition, as
        // the legacy client does (android-app/src/app/app_core.js, onWsMessage).
        this.activityProgress = null;
        break;
      case 'activity_progress':
        this.activityProgress = event;
        break;
      case 'config_changed':
        this.deferRefresh(event.files, event);
        break;
      case 'button':
        this.lastButton = event;
        break;
      case 'update_state':
        this.updateState = event;
        break;
      case 'sleep_timer':
        this.sleepTimer = event;
        break;
      case 'bt_status':
        this.btStatus = event;
        break;
      case 'rf_status':
        this.rfStatus = event;
        break;
      case 'mqtt_status':
        this.mqttStatus = event;
        break;
      case 'ir_received':
        this.irReceived = event;
        break;
      case 'ir_capture':
        this.irCapture = event;
        break;
      case 'device_state':
        this.deviceStates = applyDeviceStates(this.deviceStates, event);
        break;
    }
  }
}

let instance: HubStore | null = null;

/**
 * The app's Hub store, created on first call. Call `start()` once when the shell mounts and
 * `dispose()` when it unmounts; the next call after dispose creates a fresh, startable store.
 * Supply the app's HTTP client and native adapters on the first call, before mounting the shell.
 * Later calls must omit options; reconfiguration requires disposing the existing store first.
 */
export function getHub(options?: HubStoreOptions): HubStore {
  if (instance && options !== undefined) {
    throw new Error('Hub store is already configured; dispose it before supplying new options');
  }
  instance ??= new HubStore(options);
  return instance;
}
