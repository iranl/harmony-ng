import { describe, expect, it } from 'vitest';
import { runningPlugin, stoppedPlugin } from '../../../test/fixtures/plugins';
import type { MarketplacePlugin } from '../../../lib/services/types';
import { pluginMatcher } from './library';

const entry: MarketplacePlugin = {
  id: 'acme-box',
  name: 'Media Box',
  author: 'Bérénice',
  description: 'Plays films.',
  version: '3.4.5',
  device_definition: { device_type: 'box', display_name: 'Streamer' },
};

describe('pluginMatcher', () => {
  it.each(['media', 'acme-box', 'films', 'berenice', 'streamer', '3.4.5'])(
    'finds a marketplace plugin by "%s"',
    (query) => expect(pluginMatcher(query)(entry)).toBe(true),
  );

  it("finds an installed plugin by its manifest's author", () => {
    const plugin = { ...runningPlugin, manifest: { author: 'René' } };
    expect(pluginMatcher('rene')(plugin)).toBe(true);
    expect(pluginMatcher('rene')(stoppedPlugin)).toBe(false);
  });

  it('ignores case and accents on both sides, and wants every word', () => {
    expect(pluginMatcher('  BOX bérénice ')(entry)).toBe(true);
    expect(pluginMatcher('box projector')(entry)).toBe(false);
  });

  it('matches everything when empty, and never a missing field', () => {
    expect(pluginMatcher(' ')(stoppedPlugin)).toBe(true);
    expect(pluginMatcher('undefined')(stoppedPlugin)).toBe(false);
  });
});
