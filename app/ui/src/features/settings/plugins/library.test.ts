import { expect, it } from 'vitest';
import { matchesPlugin } from './library';

it('uses plugin kinds, including the default for old installed manifests', () => {
  const entry = { id: 'old-remote' };
  expect(matchesPlugin({ ...entry, manifest: {} }, 'device', '')).toBe(true);
  expect(matchesPlugin({ ...entry, manifest: { kind: 'remote' } }, 'remote', '')).toBe(true);
  expect(matchesPlugin(entry, 'remote', '')).toBe(false);
  expect(matchesPlugin(entry, 'device', '')).toBe(false);
  expect(matchesPlugin({ ...entry, kind: 'other' }, 'device', '')).toBe(false);
  expect(
    matchesPlugin({ ...entry, kind: 'remote', manifest: { kind: 'device' } }, 'remote', ''),
  ).toBe(false);
});

it('searches across words and metadata without accents, case or separators', () => {
  const row = { id: 'demo-tv', manifest: { author: 'René' } };
  expect(matchesPlugin(row, '', 'rene DEMO_tv')).toBe(true);
  expect(matchesPlugin(row, '', 'rene projector')).toBe(false);
});
