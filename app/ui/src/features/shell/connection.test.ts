import { describe, expect, it } from 'vitest';
import { connectionView } from './connection';

describe('connectionView', () => {
  it('offers Retry for an unreachable Hub', () => {
    expect(connectionView('unreachable', false, false)).toEqual({
      tone: 'error',
      messageKey: 'errors.hub_unreachable',
      retry: true,
      busy: false,
    });
    // A Retry that failed again is offered again.
    expect(connectionView('unreachable', false, true)?.busy).toBe(false);
  });

  it('keeps the banner busy while Retry asks the Hub again', () => {
    expect(connectionView('connecting', false, true)).toMatchObject({ retry: true, busy: true });
  });

  it('says it is connecting only once the grace period is over', () => {
    expect(connectionView('connecting', false, false)).toBeNull();
    expect(connectionView('connecting', true, false)).toEqual({
      tone: 'warning',
      messageKey: 'connection.connecting',
      retry: false,
      busy: false,
    });
  });

  it('shows nothing when connected or signed out (the sign-in card shows then)', () => {
    expect(connectionView('connected', false, true)).toBeNull();
    expect(connectionView('unauthorized', true, false)).toBeNull();
  });
});
