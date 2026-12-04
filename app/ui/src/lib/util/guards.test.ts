import { describe, expect, it } from 'vitest';
import { isRecord } from './guards';

describe('isRecord', () => {
  it('accepts any non-null object', () => {
    expect(isRecord({})).toBe(true);
    expect(isRecord({ type: 'snapshot' })).toBe(true);
    expect(isRecord(Object.create(null))).toBe(true);
  });

  it('rejects null and values that cannot carry properties', () => {
    expect(isRecord(null)).toBe(false);
    expect(isRecord(undefined)).toBe(false);
    expect(isRecord('activity_state')).toBe(false);
    expect(isRecord(42)).toBe(false);
  });
});
