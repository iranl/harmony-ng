/**
 * Real-time Hub client: snapshot, sequenced events, reconnects and the fallback polling used
 * while the socket is down. Protocol: docs/API.md section 10.
 */
import { isRecord } from '../util/guards';
import type { HubEvent, HubEventMap, HubEventName, HubSnapshot } from './types';
import { HubEventEmitter } from './wsEvents';
import { HubWsError, WsRequestBook, type HubRequestOptions } from './wsRequests';
import { activityStateFromRest, isHubEventName, resyncFor, sequenceGap } from './wsProtocol';
import { TransitionPoller, type TransitionPollOptions } from './wsPolling';
import type {
  HubWebSocket,
  HubWsOptions,
  HubWsState,
  OnlineSource,
  ReconnectOptions,
  VisibilitySource,
} from './wsTypes';
import { withToken } from './wsUrl';

const DEFAULT_RECONNECT: ReconnectOptions = {
  initialDelayMs: 1000,
  maxDelayMs: 30000,
  factor: 2,
  jitter: 0.2,
};

const DEFAULT_REQUEST_TIMEOUT_MS = 4000;
const DEFAULT_PROBE_TIMEOUT_MS = 3000;
const OPEN_TIMEOUT_MS = 10000;
const OPEN = 1;

function defaultVisibility(): VisibilitySource | null {
  return typeof document === 'undefined' ? null : document;
}

function defaultOnline(): OnlineSource | null {
  return typeof window === 'undefined' ? null : window;
}

export class HubWsClient {
  readonly events = new HubEventEmitter();

  private readonly options: HubWsOptions;
  private readonly reconnectOptions: ReconnectOptions;
  private readonly requests = new WsRequestBook();
  private readonly poller: TransitionPoller;
  private socket: HubWebSocket | null = null;
  private state: HubWsState = 'idle';
  private token: HubWsOptions['token'];
  private openTimer: ReturnType<typeof setTimeout> | null = null;
  private idleTimer: ReturnType<typeof setTimeout> | null = null;
  private reconnectTimer: ReturnType<typeof setTimeout> | null = null;
  private reconnectAttempt = 0;
  private transitionActive = false;
  private visibility: VisibilitySource | null;
  private readonly onVisibilityChange: () => void;
  private wanted = false;
  private paused = false;
  private destroyed = false;
  private snapshotValue: HubSnapshot | null = null;
  private lastSeqValue: number | null = null;
  private online: OnlineSource | null;
  private readonly onOnline: () => void;
  private readonly probeTimeoutMs: number;
  private probeAfterOpen = false;
  private verifying = false;

  constructor(options: HubWsOptions) {
    this.options = options;
    this.token = options.token ?? null;
    this.reconnectOptions = { ...DEFAULT_RECONNECT, ...options.reconnect };
    this.visibility = options.visibility === undefined ? defaultVisibility() : options.visibility;
    this.online = options.online === undefined ? defaultOnline() : options.online;
    this.probeTimeoutMs = options.probeTimeoutMs ?? DEFAULT_PROBE_TIMEOUT_MS;
    this.onVisibilityChange = () => {
      if (this.destroyed || !this.visibility) return;
      if (this.visibility.visibilityState === 'hidden') this.pause();
      else this.resume();
    };
    // A browser that just regained its link may still hold a dead socket: probe before trusting it.
    this.onOnline = () => {
      if (!this.canRun) return;
      if (this.isOpen) void this.verifyConnection();
      else this.reconnectNow();
    };
    this.poller = new TransitionPoller(
      () => this.options.transitionPoll ?? null,
      () => this.pollingAllowed(),
      (state) => this.emitEvent(activityStateFromRest(state)),
    );
  }

  get stateValue(): HubWsState {
    return this.state;
  }

  get snapshot(): HubSnapshot | null {
    return this.snapshotValue;
  }

  get lastSeq(): number | null {
    return this.lastSeqValue;
  }

  get isOpen(): boolean {
    return this.state === 'open' && this.socket?.readyState === OPEN;
  }

  private get active(): boolean {
    return !this.destroyed && this.wanted;
  }

  /** True while the client may hold a socket: active and not paused by a hidden page. */
  private get canRun(): boolean {
    return this.active && !this.paused;
  }

  setToken(token: string | null): void {
    this.token = token;
  }

  on<K extends HubEventName>(name: K, listener: (event: HubEventMap[K]) => void): () => void {
    return this.events.on(name, listener);
  }

  off<K extends HubEventName>(name: K, listener: (event: HubEventMap[K]) => void): void {
    this.events.off(name, listener);
  }

  /** Sends one frame as-is (docs/API.md 10.1 to 10.7d); use {@link request} when a reply is expected. */
  send(frame: Record<string, unknown>): boolean {
    return this.sendFrame(frame);
  }

  /**
   * Sends `{ action, ...payload, msgId }` and resolves with the frame carrying the same `msgId`
   * (pong, ack, snapshot or state reply), like the legacy `sendWsCommand`.
   */
  request<T = Record<string, unknown>>(
    action: string,
    payload: Record<string, unknown> = {},
    options: HubRequestOptions = {},
  ): Promise<T> {
    if (!this.isOpen) {
      return Promise.reject(new HubWsError('not-open', 'Hub WebSocket is not open'));
    }

    const socket = this.socket;
    const msgId = this.requests.nextId();
    const frame = { ...payload, action, msgId };
    try {
      this.serializeFrame(frame);
    } catch (error) {
      return Promise.reject(error);
    }
    const reply = this.requests.wait<T>(
      msgId,
      action,
      options.timeoutMs ?? DEFAULT_REQUEST_TIMEOUT_MS,
    );
    if (!this.sendFrame(frame)) {
      this.requests.cancel(
        msgId,
        new HubWsError('send', `Could not send ${action} to the Hub`, msgId),
      );
    }
    return reply.catch((error: unknown) => {
      if (error instanceof HubWsError && error.kind === 'timeout' && this.socket === socket) {
        void this.verifyConnection();
      }
      throw error;
    });
  }

  /** Pings the Hub; `false` on timeout, a closed socket or a frame the Hub refused to take. */
  async ping(timeoutMs: number = DEFAULT_PROBE_TIMEOUT_MS): Promise<boolean> {
    try {
      await this.request('ping', {}, { timeoutMs });
      return true;
    } catch {
      return false;
    }
  }

  private serializeFrame(frame: Record<string, unknown>): string {
    const data = JSON.stringify(frame);
    if (new TextEncoder().encode(data).byteLength > 4095) {
      throw new HubWsError(
        'frame-too-large',
        'This app limits WebSocket frames to 4095 bytes; use POST /api/ir-raw for large IR commands',
      );
    }
    return data;
  }

  private sendFrame(frame: Record<string, unknown>): boolean {
    const socket = this.socket;
    if (!this.canRun || !socket || this.state !== 'open' || socket.readyState !== OPEN)
      return false;
    try {
      socket.send(this.serializeFrame(frame));
      return true;
    } catch (error) {
      if (error instanceof HubWsError) this.options.onError?.(error);
      return false;
    }
  }

  /** Opens the socket now. A hidden page keeps it closed until {@link resume}. */
  connect(): void {
    if (this.destroyed) return;
    if (!this.wanted) this.reconnectAttempt = 0;
    this.wanted = true;
    this.visibility?.addEventListener('visibilitychange', this.onVisibilityChange);
    this.online?.addEventListener('online', this.onOnline);
    if (this.visibility?.visibilityState === 'hidden') {
      this.pause();
      return;
    }
    this.paused = false;
    this.openSocket();
  }

  /** Closes the socket, stops reconnecting and stops watching the page until the next connect. */
  disconnect(): void {
    this.wanted = false;
    this.unlisten();
    this.clearReconnectTimer();
    this.poller.stop();
    this.closeSocket();
    this.setState('closed');
  }

  /** Retry action behind the unreachable banner: resets the backoff and tries at once. */
  reconnectNow(): void {
    if (this.destroyed) return;
    this.wanted = true;
    this.paused = this.visibility?.visibilityState === 'hidden';
    this.reconnectAttempt = 0;
    this.clearReconnectTimer();
    this.closeSocket();
    this.setState('closed');
    this.connect();
    void this.checkHealth();
  }

  /** Probe used by the store to tell "connecting" from "unreachable". */
  async checkHealth(): Promise<boolean> {
    if (!this.options.healthCheck) return true;
    try {
      const reachable = await this.options.healthCheck();
      if (!this.destroyed) this.options.onHealthResult?.(reachable);
      return reachable;
    } catch {
      if (!this.destroyed) this.options.onHealthResult?.(false);
      return false;
    }
  }

  /** Registers the REST fallback used while an activity transition runs without a socket. */
  watchTransitions(options: TransitionPollOptions): void {
    this.options.transitionPoll = options;
    if (this.transitionActive) this.poller.start();
  }

  /**
   * The Hub took a transition over REST while the socket is down: no event says it started, so
   * the REST fallback follows it until the Hub reports a settled state (UI_INVENTORY 19.05). On an
   * open socket nothing polls, but a socket that drops before the transition's first event
   * leaves the fallback to follow it.
   */
  expectTransition(): void {
    this.setTransition(1);
  }

  unwatchTransitions(): void {
    this.options.transitionPoll = null;
    this.poller.stop();
  }

  pause(): void {
    if (this.destroyed) return;
    this.paused = true;
    this.clearReconnectTimer();
    this.poller.stop();
    this.closeSocket();
    this.setState('paused');
  }

  resume(): void {
    if (!this.active || !this.paused) return;
    this.paused = false;
    if (this.isOpen) {
      // The page was hidden without closing the socket (e.g. only the browser suspended it).
      void this.verifyConnection();
      return;
    }
    this.probeAfterOpen = true;
    this.openSocket();
    void this.checkHealth();
  }

  /**
   * Sends a ping on an open socket. A dead link can leave the socket "open" for minutes
   * (docs/API.md 10.15 only makes the Hub drop silent clients), so the client proves it itself and
   * reconnects at once when no pong comes back.
   */
  private async verifyConnection(): Promise<void> {
    if (this.verifying || !this.canRun || !this.isOpen) return;
    const socket = this.socket;
    this.verifying = true;
    try {
      const answered = await this.ping(this.probeTimeoutMs);
      if (this.canRun && this.socket === socket && !answered) this.reconnectNow();
    } finally {
      this.verifying = false;
    }
  }

  private armIdleProbe(): void {
    this.clearIdleTimer();
    if (!this.isOpen) return;
    this.idleTimer = setTimeout(() => {
      this.idleTimer = null;
      void this.verifyConnection();
    }, 30000);
  }

  private clearIdleTimer(): void {
    if (this.idleTimer !== null) clearTimeout(this.idleTimer);
    this.idleTimer = null;
  }

  destroy(): void {
    if (this.destroyed) return;
    this.destroyed = true;
    this.wanted = false;
    this.clearReconnectTimer();
    this.poller.stop();
    this.closeSocket();
    this.unlisten();
    this.visibility = null;
    this.online = null;
    this.events.clear();
    this.setState('closed');
  }

  private unlisten(): void {
    this.visibility?.removeEventListener('visibilitychange', this.onVisibilityChange);
    this.online?.removeEventListener('online', this.onOnline);
  }

  private openSocket(): void {
    if (!this.canRun) return;
    if (this.state === 'open' || this.state === 'connecting') return;

    const rawUrl = typeof this.options.url === 'function' ? this.options.url() : this.options.url;
    if (!rawUrl) {
      this.setState('closed');
      return;
    }

    this.setState('connecting');
    const url = withToken(
      rawUrl,
      typeof this.token === 'function' ? this.token() : (this.token ?? null),
    );

    let socket: HubWebSocket;
    try {
      socket = this.options.socketFactory
        ? this.options.socketFactory(url)
        : (new WebSocket(url) as unknown as HubWebSocket);
    } catch {
      this.options.onOpenFailure?.();
      this.setState('closed');
      this.scheduleReconnect();
      return;
    }

    this.socket = socket;
    socket.onopen = () => {
      if (this.socket !== socket) return;
      this.clearOpenTimer();
      this.reconnectAttempt = 0;
      this.setState('open');
      this.armIdleProbe();
      // A live socket supersedes the REST fallback (docs/UI_DESIGN 1: never poll where an event exists).
      this.poller.stop();
      if (this.probeAfterOpen) {
        this.probeAfterOpen = false;
        void this.verifyConnection();
      }
    };
    socket.onmessage = (event) => {
      if (this.socket !== socket) return;
      this.armIdleProbe();
      this.handleRawMessage(event.data);
    };
    const disconnected = () => {
      if (this.socket !== socket) return;
      if (this.state === 'connecting') this.options.onOpenFailure?.();
      this.closeSocket();
      this.setState('closed');
      this.poller.start();
      this.scheduleReconnect();
    };
    this.openTimer = setTimeout(disconnected, OPEN_TIMEOUT_MS);
    socket.onclose = disconnected;
    socket.onerror = () => {
      if (this.socket !== socket) return;
      this.options.onError?.(new Error('Hub WebSocket connection failed'));
      if (this.state === 'connecting') disconnected();
    };
  }

  private clearOpenTimer(): void {
    if (this.openTimer !== null) clearTimeout(this.openTimer);
    this.openTimer = null;
  }

  private closeSocket(): void {
    this.clearOpenTimer();
    this.clearIdleTimer();
    const socket = this.socket;
    this.socket = null;
    this.requests.rejectAll('closed', 'Hub WebSocket closed');
    if (!socket) return;
    socket.onopen = null;
    socket.onmessage = null;
    socket.onclose = null;
    socket.onerror = null;
    try {
      socket.close();
    } catch {
      // Closing a socket that already went away is not an error.
    }
  }

  private scheduleReconnect(): void {
    if (!this.canRun || this.reconnectTimer !== null) return;

    const { initialDelayMs, maxDelayMs, factor, jitter } = this.reconnectOptions;
    const base = Math.min(maxDelayMs, initialDelayMs * factor ** this.reconnectAttempt);
    const random = this.options.random ?? Math.random;
    const spread = base * jitter * (random() * 2 - 1);
    const delay = Math.round(Math.min(maxDelayMs, Math.max(0, base + spread)));
    this.reconnectAttempt += 1;

    this.reconnectTimer = setTimeout(() => {
      this.reconnectTimer = null;
      void this.attemptReconnect();
    }, delay);
  }

  private async attemptReconnect(): Promise<void> {
    if (!this.canRun) return;
    await this.checkHealth();
    if (!this.canRun) return;
    this.openSocket();
  }

  private clearReconnectTimer(): void {
    if (this.reconnectTimer === null) return;
    clearTimeout(this.reconnectTimer);
    this.reconnectTimer = null;
  }

  private setState(next: HubWsState): void {
    if (this.state === next) return;
    this.state = next;
    this.options.onStatus?.(next);
  }

  private handleRawMessage(raw: unknown): void {
    if (typeof raw !== 'string') return;
    let parsed: unknown;
    try {
      parsed = JSON.parse(raw) as unknown;
    } catch {
      this.options.onError?.(new Error('Malformed Hub WebSocket frame'));
      return;
    }
    if (!isRecord(parsed)) return;

    // A reply can also be a pushed event (a `get_state` reply is an `activity_state`): settle the
    // request first, then route it so a listener still sees it.
    this.requests.settle(parsed);

    if (parsed.type === 'snapshot') {
      this.acceptSnapshot(parsed as unknown as HubSnapshot);
      return;
    }
    if (!this.acceptSequence(parsed.seq)) return;
    if (typeof parsed.type === 'string' && isHubEventName(parsed.type)) {
      this.emitEvent(parsed as unknown as HubEvent);
    }
  }

  private acceptSnapshot(snapshot: HubSnapshot): void {
    const previous = this.snapshotValue;
    const previousSeq = this.lastSeqValue;
    if (previous !== null && previousSeq !== null) {
      const resync = resyncFor(previous, previousSeq, snapshot);
      if (resync) this.options.onResync?.(resync);
    }

    this.snapshotValue = snapshot;
    // The snapshot is the authoritative sequence of this daemon run (docs/API.md 10.14); it is
    // also the first frame, so no earlier event of the connection can be newer than it.
    this.lastSeqValue = typeof snapshot.seq === 'number' ? snapshot.seq : null;
    this.setTransition(snapshot.activity_state?.state);
    this.options.onSnapshot?.(snapshot);
  }

  private acceptSequence(seq: unknown): boolean {
    if (typeof seq === 'number') {
      if (this.lastSeqValue !== null) {
        if (seq <= this.lastSeqValue) return false;
        const gap = sequenceGap(this.lastSeqValue, seq);
        if (gap) this.options.onSequenceGap?.(gap);
      }
      this.lastSeqValue = seq;
    }
    return true;
  }

  private emitEvent(event: HubEvent): void {
    if (event.type === 'activity_state') {
      this.setTransition(event.state);
    }
    this.events.emit(event.type, event);
  }

  private setTransition(state: number | undefined): void {
    this.transitionActive = state === 1 || state === 3;
    if (this.transitionActive) this.poller.start();
    else this.poller.stop();
  }

  private pollingAllowed(): boolean {
    return this.canRun && this.transitionActive && this.state !== 'open';
  }
}
