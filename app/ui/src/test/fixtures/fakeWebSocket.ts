import { vi } from 'vitest';
import type { HubWebSocket } from '../../lib/services/wsTypes';

/**
 * Minimal `WebSocket` double for the service tests. It records the URL it was opened with and
 * lets a test drive `open`, `message` and `close` by hand.
 */
export class FakeWebSocket implements HubWebSocket {
  static instances: FakeWebSocket[] = [];

  static reset(): void {
    FakeWebSocket.instances = [];
  }

  readyState = 0;
  onopen: ((event: Event) => void) | null = null;
  onmessage: ((event: MessageEvent) => void) | null = null;
  onclose: ((event: CloseEvent) => void) | null = null;
  onerror: ((event: Event) => void) | null = null;
  readonly url: string;
  readonly sent: string[] = [];
  readonly close = vi.fn(() => {
    this.readyState = 3;
    this.onclose?.({} as CloseEvent);
  });

  constructor(url: string) {
    this.url = url;
    FakeWebSocket.instances.push(this);
  }

  send(data: string): void {
    this.sent.push(data);
  }

  open(): void {
    this.readyState = 1;
    this.onopen?.({} as Event);
  }

  message(data: unknown): void {
    this.onmessage?.({
      data: typeof data === 'string' ? data : JSON.stringify(data),
    } as MessageEvent);
  }

  fail(error = new Error('socket failed')): void {
    this.onerror?.({ error } as unknown as Event);
  }
}
