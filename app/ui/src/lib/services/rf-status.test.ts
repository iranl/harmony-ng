import { describe, expect, it } from 'vitest';
import type { RfOtaState, RfSlot, RfStatus } from './types';
import { rfStatusFixture, rfStatusStoppedFixture } from '../../test/fixtures/rfStatus';
import {
  NO_OTA_TRACK,
  ackPercent,
  followOta,
  batteryReport,
  hasAddress,
  isRemote,
  lastSeenAgo,
  mayRunHubBuild,
  otaView,
  pendingPushTarget,
  rfActionsLocked,
  rfSlots,
  slotKind,
  updateLocked,
  updateOffer,
} from './rf-status';

const [ultimate, companion] = rfStatusFixture.slots as [RfSlot, RfSlot];
const idleOta = rfStatusFixture.ota as RfOtaState;
const withOta = (ota: Partial<RfOtaState>): RfStatus => ({
  ...rfStatusFixture,
  ota: { ...idleOta, ...ota },
});

describe('rf-status', () => {
  it('lists the six slots in order, a missing one empty', () => {
    const slots = rfSlots(rfStatusStoppedFixture);
    expect(slots.map((slot) => slot.slot)).toEqual([1, 2, 3, 4, 5, 6]);
    expect(slots.every((slot) => !slot.active)).toBe(true);
    expect(rfSlots(null)).toHaveLength(6);
    expect(rfSlots(rfStatusFixture)[0]).toBe(ultimate);
  });

  it('tells a touchscreen remote from a Companion and an empty slot', () => {
    expect(slotKind(ultimate)).toBe('screen');
    expect(slotKind(companion)).toBe('screenless');
    expect(slotKind({ slot: 3, active: false, has_screen: true })).toBe('empty');
  });

  it('does not count a USB dongle or an empty slot as a remote', () => {
    expect(isRemote(ultimate)).toBe(true);
    expect(isRemote(companion)).toBe(true);
    expect(isRemote({ ...companion, model: 'usb_dongle' })).toBe(false);
    expect(isRemote({ ...ultimate, active: false })).toBe(false);
  });

  it('knows a real address from a placeholder', () => {
    expect(hasAddress('CA5B3962')).toBe(true);
    expect(hasAddress('None')).toBe(false);
    expect(hasAddress('00000000')).toBe(false);
    expect(hasAddress(undefined)).toBe(false);
  });

  it('shows a battery only once the remote reported one', () => {
    expect(batteryReport(ultimate)?.percent).toBe(87);
    expect(batteryReport(companion)).toBeNull();
    // A report from before the Hub's clock was set has no time but a value.
    const early = { ...ultimate, battery: { ...ultimate.battery!, reported_at: null } };
    expect(batteryReport(early)?.percent).toBe(87);
  });

  it('says how long ago the remote was heard in the largest whole unit', () => {
    expect(lastSeenAgo(-1)).toBeNull();
    expect(lastSeenAgo(0)).toEqual({ value: 0, unit: 'second' });
    expect(lastSeenAgo(238)).toEqual({ value: 3, unit: 'minute' });
    expect(lastSeenAgo(7300)).toEqual({ value: 2, unit: 'hour' });
    expect(lastSeenAgo(200000)).toEqual({ value: 2, unit: 'day' });
  });

  it('counts acknowledged sends', () => {
    expect(ackPercent(ultimate.link!)).toBe(97);
    expect(ackPercent(companion.link!)).toBeNull();
  });

  it('follows an RF update from download to install or failure', () => {
    expect(otaView(null).phase).toBe('idle');
    expect(otaView(withOta({ slot: 1 })).slot).toBe(0);
    const preparing = otaView(withOta({ slot: 1, status: 3, error: 'Preparing OTA update...' }));
    expect(preparing).toMatchObject({ phase: 'preparing', slot: 1, error: '' });
    const sending = otaView(
      withOta({
        in_progress: true,
        slot: 2,
        status: 1,
        sent_chunks: 45,
        total_chunks: 100,
        sent_bytes: 46080,
        total_bytes: 102400,
      }),
    );
    expect(sending).toMatchObject({ phase: 'sending', slot: 2, percent: 45, sentKb: 45 });
    expect(sending.totalKb).toBe(100);
    const failed = otaView(withOta({ slot: 2, status: -1, error: 'Chunk 4 ACK timeout' }));
    expect(failed).toMatchObject({ phase: 'failed', error: 'Chunk 4 ACK timeout' });
  });

  it('ends the install once the remote no longer has the update offered', () => {
    const installing = withOta({ slot: 1, status: 2 });
    const offered = { ...installing, slots: [{ ...ultimate, ota_available: true }, companion] };

    expect(otaView(offered).phase).toBe('installing');
    // The Hub stays on status 2 until hub_rf restarts; the remote reported its new version.
    expect(otaView(installing).phase).toBe('idle');
  });

  it('locks the other RF actions while sending, and a second update from the download on', () => {
    expect(rfActionsLocked(rfStatusFixture)).toBe(false);
    expect(updateLocked(rfStatusFixture)).toBe(false);
    expect(rfActionsLocked(withOta({ status: 3, slot: 1 }))).toBe(false);
    expect(updateLocked(withOta({ status: 3, slot: 1 }))).toBe(true);
    const sending = withOta({ in_progress: true, status: 1, slot: 1 });
    expect(rfActionsLocked(sending)).toBe(true);
    expect(updateLocked(sending)).toBe(true);
    expect(updateLocked(withOta({ status: 2, slot: 1 }))).toBe(false);
  });

  it('offers an update the Hub offers, or USB for a remote older than 2.4.0', () => {
    expect(updateOffer(ultimate)).toBe('none');
    expect(updateOffer({ ...ultimate, ota_available: true })).toBe('available');
    expect(updateOffer({ ...ultimate, ota_available: false, needs_usb: true })).toBe('usb');
    expect(
      updateOffer({ ...ultimate, ota_available: false, needs_usb: true, needs_kernel6: true }),
    ).toBe('kernel6');
    expect(updateOffer({ ...companion, ota_available: true })).toBe('none');
  });

  it('flags a remote that may already run the Hub development build', () => {
    const elite = { ...ultimate, sw_version: '4.0.0', ota_available: true, ota_sent: null };
    expect(mayRunHubBuild(elite, '4.0.0.24')).toBe(true);
    expect(mayRunHubBuild(elite, 'v4.0.0.24')).toBe(true);
    expect(mayRunHubBuild(elite, '4.0.1')).toBe(false);
    expect(mayRunHubBuild({ ...elite, sw_version: '3.9.9' }, '4.0.0.24')).toBe(false);
    // The Hub knows what it sent itself.
    expect(mayRunHubBuild({ ...elite, ota_sent: '4.0.0.24' }, '4.0.0.24')).toBe(false);
    expect(mayRunHubBuild(elite, undefined)).toBe(false);
  });

  it('names the remotes waiting for a push', () => {
    expect(pendingPushTarget(rfStatusFixture)).toBeNull();
    expect(pendingPushTarget({ ...rfStatusFixture, sync_pending: true })).toBe(0);
    expect(
      pendingPushTarget({ ...rfStatusFixture, sync_pending: true, sync_pending_slot: 2 }),
    ).toBe(2);
    expect(
      pendingPushTarget({ ...rfStatusFixture, sync_pending: true, sync_pending_slot: 9 }),
    ).toBe(0);
    expect(pendingPushTarget({ ...rfStatusStoppedFixture, sync_pending: true })).toBeNull();
  });

  describe('followOta', () => {
    const at = (ota: Partial<RfOtaState>, slot: Partial<RfSlot>): RfStatus => ({
      ...withOta(ota),
      slots: [{ ...ultimate, ...slot }, companion],
    });
    const sending = at(
      { in_progress: true, status: 1, slot: 1, sent_chunks: 9000, total_chunks: 9736 },
      { ota_available: true, sw_version: '4.0.0' },
    );

    it('ends as done when the remote reports its new version, whatever the chunk count', () => {
      // The Elite of 2026-12-21: no read saw "installing" alone, and 9733 of 9736 chunks.
      let track = followOta(NO_OTA_TRACK, sending, 1);
      expect(track).toEqual({ slot: 1, outcome: null });
      track = followOta(
        track,
        at(
          { in_progress: false, status: 2, slot: 1, sent_chunks: 9733, total_chunks: 9736 },
          { ota_available: false, sw_version: '4.0.1' },
        ),
        2,
      );
      expect(track).toEqual({
        slot: 0,
        outcome: { kind: 'done', slot: 1, version: '4.0.1', at: 2 },
      });
      // Later idle reads keep the outcome.
      expect(followOta(track, at({}, { ota_available: false }), 3)).toBe(track);
    });

    it('ends as stopped when the update is still offered', () => {
      const track = followOta(
        followOta(NO_OTA_TRACK, sending, 1),
        at({}, { ota_available: true }),
        2,
      );
      expect(track).toEqual({ slot: 0, outcome: { kind: 'stopped', slot: 1 } });
    });

    it('leaves a failure to the status, and starts over with the next update', () => {
      const failed = followOta(
        followOta(NO_OTA_TRACK, sending, 1),
        at({ status: -1, slot: 1, error: 'Low battery' }, { ota_available: true }),
        2,
      );
      expect(failed).toEqual(NO_OTA_TRACK);
      const stopped = { slot: 0, outcome: { kind: 'stopped', slot: 1 } } as const;
      expect(followOta(stopped, sending, 3)).toEqual({ slot: 1, outcome: null });
    });

    it('concludes nothing without an update seen under way', () => {
      expect(followOta(NO_OTA_TRACK, at({}, { ota_available: false }), 1)).toBe(NO_OTA_TRACK);
    });
  });
});
