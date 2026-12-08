/** Why a WebSocket request failed: the socket was shut, slow or absent. */
export type HubWsErrorKind = 'not-open' | 'timeout' | 'closed' | 'send' | 'frame-too-large';

/** A failed WebSocket request, `kind` saying whether the socket was shut, slow or absent. */
export class HubWsError extends Error {
  readonly kind: HubWsErrorKind;
  readonly msgId: number | null;

  constructor(kind: HubWsErrorKind, message: string, msgId: number | null = null) {
    super(message);
    this.name = 'HubWsError';
    this.kind = kind;
    this.msgId = msgId;
  }
}

export interface HubRequestOptions {
  /** Milliseconds to wait for the reply; the client's default applies when omitted. */
  timeoutMs?: number;
}

const MAX_MSG_ID = 0x7fffffff;

interface PendingRequest {
  resolve: (frame: Record<string, unknown>) => void;
  reject: (error: HubWsError) => void;
  timer: ReturnType<typeof setTimeout>;
}

/**
 * Correlates outgoing requests with the reply carrying their `msgId`. A request is rejected when
 * the socket closes, the frame cannot be sent, or the reply does not arrive in time.
 */
export class WsRequestBook {
  private readonly pending = new Map<number, PendingRequest>();
  private seq = 0;

  nextId(): number {
    this.seq = this.seq >= MAX_MSG_ID ? 1 : this.seq + 1;
    return this.seq;
  }

  /** Starts waiting for the reply to `msgId`; call it before the frame goes out. */
  wait<T>(msgId: number, action: string, timeoutMs: number): Promise<T> {
    return new Promise<T>((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(msgId);
        reject(
          new HubWsError(
            'timeout',
            `The Hub did not answer ${action} within ${timeoutMs} ms`,
            msgId,
          ),
        );
      }, timeoutMs);

      this.pending.set(msgId, {
        resolve: (frame) => resolve(frame as T),
        reject,
        timer,
      });
    });
  }

  /** Rejects one request whose frame the socket refused. */
  cancel(msgId: number, error: HubWsError): void {
    const request = this.pending.get(msgId);
    if (!request) return;
    this.pending.delete(msgId);
    clearTimeout(request.timer);
    request.reject(error);
  }

  /** Resolves the request a reply frame belongs to, if it belongs to one. */
  settle(frame: Record<string, unknown>): void {
    if (typeof frame.msgId !== 'number') return;
    const request = this.pending.get(frame.msgId);
    if (!request) return;
    this.pending.delete(frame.msgId);
    clearTimeout(request.timer);
    request.resolve(frame);
  }

  rejectAll(kind: HubWsErrorKind, message: string): void {
    const requests = [...this.pending.values()];
    this.pending.clear();
    for (const request of requests) {
      clearTimeout(request.timer);
      request.reject(new HubWsError(kind, message));
    }
  }
}
