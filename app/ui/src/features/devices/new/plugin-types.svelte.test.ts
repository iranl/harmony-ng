import { describe, expect, it } from 'vitest';
import type { InstalledPlugin, MarketplacePlugin } from '../../../lib/services/types';
import { marketplaceFixture, pluginsFixture, runningPlugin } from '../../../test/fixtures/plugins';
import { mockHubHttp } from '../../../test/mock-hub-http';
import { PluginTypes } from './plugin-types.svelte';

const offer: MarketplacePlugin = marketplaceFixture[1];

function hub(listAfterInstall: InstalledPlugin[]) {
  let installed: InstalledPlugin[] = pluginsFixture.plugins;
  return mockHubHttp(
    async (path: string) =>
      path === '/api/plugins'
        ? { ok: true, plugins: installed }
        : {
            marketplace: [
              ...marketplaceFixture,
              { ...offer, id: 'too-new', compatible: false },
              { ...offer, id: 'no-archive', download_url: undefined },
              { ...offer, id: runningPlugin.id },
            ],
          },
    async () => {
      installed = listAfterInstall;
      return { ok: true };
    },
  );
}

describe('PluginTypes', () => {
  it('lists the installed device types and offers only installable new ones', async () => {
    const types = new PluginTypes(hub([]));
    await types.load();
    expect(types.types.map((plugin) => plugin.id)).toEqual([runningPlugin.id]);
    expect(types.catalog).toBeNull();

    await expect(types.offer('demo-receiver')).resolves.toEqual(offer);
    // Left out: the installed demo-tv, too-new that cannot run here, no-archive that has nothing
    // to download, and the fixture's entries that add no device type.
    expect(types.offers.map((entry) => entry.id)).toEqual(['demo-receiver']);
  });

  it('installs an entry and gives the plugin as the Hub then lists it', async () => {
    const receiver = { ...runningPlugin, id: 'demo-receiver', name: 'Demo Receiver' };
    const types = new PluginTypes(hub([...pluginsFixture.plugins, receiver]));
    await types.load();

    await expect(types.install(offer)).resolves.toEqual(receiver);
    expect(types.find('demo-receiver')).toEqual(receiver);
  });

  it('fails when the Hub does not list the plugin after its install', async () => {
    const types = new PluginTypes(hub(pluginsFixture.plugins));
    await types.load();

    await expect(types.install(offer)).rejects.toThrow(
      'The Hub does not list Demo Receiver after its install.',
    );
  });
});
