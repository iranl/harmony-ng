import { describe, expect, it } from 'vitest';
import {
  deviceStateEventFixture,
  deviceStateOnFixture,
  deviceStateUnknownFixture,
} from '../../test/fixtures/deviceState';
import { snapshotFixture } from '../../test/fixtures/snapshot';
import { applyDeviceStates, deviceStatesFromSnapshot, sequenceGap } from './wsProtocol';

describe('sequenceGap', () => {
  it.each([4, 5, 6])('does not report a gap from 5 to %s', (received) => {
    expect(sequenceGap(5, received)).toBeNull();
  });

  it.each([
    [7, 1],
    [8, 2],
    [15, 9],
  ])('counts exactly the missed frames from 5 to %s', (received, missed) => {
    expect(sequenceGap(5, received)).toEqual({ lastSeq: 5, received, missed });
  });
});

describe('device states', () => {
  it('reads every entry of the snapshot by device id', () => {
    expect(deviceStatesFromSnapshot(snapshotFixture)).toEqual({
      '2001': deviceStateOnFixture,
      '2002': deviceStateUnknownFixture,
    });
  });

  it('has none for a Hub whose snapshot carries no device state', () => {
    expect(deviceStatesFromSnapshot({ ...snapshotFixture, device_state: undefined })).toEqual({});
  });

  it('replaces a changed entry and drops a removed one', () => {
    const before = deviceStatesFromSnapshot(snapshotFixture);

    const after = applyDeviceStates(before, deviceStateEventFixture);

    expect(after).toEqual({ '2001': deviceStateEventFixture.devices[0] });
    // A new object: the store's raw state only notices a new value.
    expect(before['2002']).toEqual(deviceStateUnknownFixture);
  });

  it('keeps an entry whose removed flag is false', () => {
    const entry = { ...deviceStateOnFixture, removed: false };

    const after = applyDeviceStates({}, { type: 'device_state', seq: 9, devices: [entry] });

    expect(after['2001']).toEqual(entry);
  });
});
