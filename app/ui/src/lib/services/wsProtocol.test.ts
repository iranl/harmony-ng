import { describe, expect, it } from 'vitest';
import { sequenceGap } from './wsProtocol';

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
