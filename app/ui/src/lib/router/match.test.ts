import { describe, expect, it } from 'vitest';
import { fillPattern, matchPath, normalizePath } from './match';

describe('normalizePath', () => {
  it('keeps a plain path as it is', () => {
    expect(normalizePath('/devices/tv-1')).toBe('/devices/tv-1');
  });

  it('strips the hash and the query string', () => {
    expect(normalizePath('#/devices/tv-1?tab=commands')).toBe('/devices/tv-1');
  });

  it('adds the leading slash and removes trailing slashes', () => {
    expect(normalizePath('devices/')).toBe('/devices');
    expect(normalizePath('/remote//')).toBe('/remote');
  });

  it('falls back to the root path', () => {
    expect(normalizePath('')).toBe('/');
    expect(normalizePath('#')).toBe('/');
    expect(normalizePath('/')).toBe('/');
  });
});

describe('matchPath', () => {
  it('matches a literal path', () => {
    expect(matchPath('/devices', '/devices')).toEqual({});
  });

  it('captures parameters', () => {
    expect(matchPath('/devices/:id/commands', '/devices/tv-1/commands')).toEqual({ id: 'tv-1' });
  });

  it('captures several parameters', () => {
    expect(matchPath('/settings/:section/:slot', '/settings/remotes/2')).toEqual({
      section: 'remotes',
      slot: '2',
    });
  });

  it('decodes percent-encoded parameters', () => {
    expect(matchPath('/devices/:id', `/devices/${encodeURIComponent('TV salon')}`)).toEqual({
      id: 'TV salon',
    });
  });

  it('rejects a different number of segments', () => {
    expect(matchPath('/devices/:id', '/devices')).toBeNull();
    expect(matchPath('/devices', '/devices/tv-1')).toBeNull();
  });

  it('rejects a different literal segment', () => {
    expect(matchPath('/devices', '/activities')).toBeNull();
  });

  it('matches the root path', () => {
    expect(matchPath('/', '/')).toEqual({});
  });

  it('rejects malformed percent-encoding', () => {
    expect(matchPath('/devices/:id', '/devices/%E0%A4%A')).toBeNull();
  });
});

describe('fillPattern', () => {
  it('replaces parameters and encodes their values', () => {
    expect(fillPattern('/devices/:id', { id: 'TV salon' })).toBe('/devices/TV%20salon');
  });

  it('keeps unknown parameters visible', () => {
    expect(fillPattern('/devices/:id', {})).toBe('/devices/:id');
  });
});
