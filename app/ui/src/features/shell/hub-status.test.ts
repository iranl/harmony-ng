import { describe, expect, it } from 'vitest';
import { hubStatus } from './hub-status';

describe('hubStatus', () => {
  it('names the Hub and its connection in words, a link to the Hubs page', () => {
    expect(hubStatus('connected', 'Living room')).toEqual({
      label: 'Living room · connected',
      tone: 'live',
      href: '#/settings/hubs',
    });
    expect(hubStatus('connecting', 'Hub')).toMatchObject({
      label: 'Hub · connecting…',
      tone: 'attention',
    });
    expect(hubStatus('unreachable', 'Hub')).toMatchObject({
      label: 'Hub · out of reach',
      tone: 'inactive',
    });
    expect(hubStatus('unauthorized', 'Hub')).toMatchObject({
      label: 'Hub · signed out',
      tone: 'attention',
    });
  });
});
