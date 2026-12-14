/** The `rf_status` event of an RF service with settings waiting for a push to every remote. */
export function pendingPushEvent(seq: number): string {
  return JSON.stringify({
    type: 'rf_status',
    seq,
    ts: seq,
    running: true,
    ok: true,
    sync_pending: true,
    sync_pending_slot: 0,
    slots: [],
  });
}
