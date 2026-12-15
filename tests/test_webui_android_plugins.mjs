import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, allowJsonImports } from './webui_fake_dom.mjs';
import { checkInstallDigest, device, installFixture, make, release } from './plugin_fixture.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const t = makeChecker('Android marketplace');

await t.check('legacy marketplace clears stale offers and stops when inventory fails', async () => {
  const { HarmonyAppPlugins } = await import('../android-app/src/app/app_plugins.js');
  const market = make(''), installed = make('');
  market.id = 'marketplaceCatalogList';
  installed.id = 'installedPluginsList';
  body.append(market, installed);
  const view = Object.create(HarmonyAppPlugins.prototype);
  const client = { getPlugins: async () => ({ ok: false }) };
  let fetched = false;
  Object.assign(view, { client, activePluginTab: 'marketplace', refreshMarketplace() { fetched = true; } });
  market.append(make('pl-card'));
  await view.reloadPluginTab();
  assert(!fetched);
  assert.equal(market.querySelector('.pl-card'), null);
  assert.match(market.innerHTML, /role="alert"/);
  client.getPlugins = async () => { client.hub = {}; return { plugins: [device] }; };
  await view.reloadPluginTab();
  assert(!fetched);
  market.remove();
  installed.remove();
});

await t.check('the client passes the published digest for URL and relayed downloads', async () => {
  const { HarmonyClientSystemRemotes } = await import('../android-app/src/api/api_system_remotes.js');
  await checkInstallDigest(stub => Object.assign(Object.create(HarmonyClientSystemRemotes.prototype), stub));
});

await t.check('the view uses the selected checksum and the refreshed inventory', async () => {
  const { HarmonyAppPlugins } = await import('../android-app/src/app/app_plugins.js');
  const stats = installFixture();
  const { client } = stats;
  const legacy = Object.assign(Object.create(HarmonyAppPlugins.prototype), {
    client, updateDeviceStudioPluginTypes() {},
  });
  assert.equal(await legacy.installPluginWithFallback(release.download_url, release.id, release.sha256, release.version), '');
  assert.equal(legacy.installedPlugins[0].version, release.version);
  assert.equal(stats.posts, 1);
  assert.equal(stats.reads, 1);
});

t.finish();
