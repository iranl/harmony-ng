import { describe, expect, it } from 'vitest';
import { hubStatus } from './hub-status';

describe('hubStatus', () => {
  it('names the Hub and its connection in words, a link to the Hubs page', () => {
    expect(hubStatus('connected', false, 'Living room')).toEqual({
      label: 'Living room · connected',
      tone: 'live',
      href: '#/settings/hubs',
    });
    expect(hubStatus('connecting', true, 'Hub')).toMatchObject({
      label: 'Hub · connecting…',
      tone: 'attention',
    });
    expect(hubStatus('unreachable', false, 'Hub')).toMatchObject({
      label: 'Hub · out of reach',
      tone: 'inactive',
    });
  });

  it('shows the name alone while connecting within the grace period, or signed out', () => {
    for (const connection of ['connecting', 'unauthorized'] as const) {
      expect(hubStatus(connection, false, 'Hub')).toEqual({
        label: 'Hub',
        tone: 'inactive',
        href: '#/settings/hubs',
      });
    }
  });
});
