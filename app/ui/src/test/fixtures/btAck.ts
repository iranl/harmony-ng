import { vi } from 'vitest';
import type { BtHub } from '../../lib/services/bluetooth';
import type { BtStatusEvent, HubAck } from '../../lib/services/types';

/** The acks of the Bluetooth actions, docs/API.md 10.7 and 10.7a. */
export const btAckFixture = (action: string): HubAck => ({
  type: 'ack',
  action,
  ok: true,
  msgId: 7,
});

/** `hub_btstack` is not running (docs/API.md 10.5, 10.7). */
export const btRefusedFixture = (action: string): HubAck => ({
  type: 'ack',
  action,
  msgId: 7,
  ok: false,
  code: 503,
  error: 'Bluetooth stack not running',
});

/**
 * A socket that acks every Bluetooth action, or answers as `answer` says: its `sendAction` mock
 * holds what was sent. `btStatus` is the pushed status, none by default.
 */
export function btSocket(
  answer: (action: string, payload: Record<string, unknown>) => Promise<HubAck> = async (action) =>
    btAckFixture(action),
  btStatus: BtStatusEvent | null = null,
) {
  const sendAction = vi.fn(answer);
  return { sendAction, btStatus } satisfies BtHub;
}
