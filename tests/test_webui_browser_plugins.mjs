import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, allowJsonImports, tick } from './webui_fake_dom.mjs';
import { checkInstallDigest, device, installFixture, remote } from './plugin_fixture.mjs';

installFakeDom();
await allowJsonImports();
const t = makeChecker('Browser marketplace');

await t.check('modular UI drops old inventory after a later response or a Hub switch', async () => {
  const { api } = await import('../frontend/src/api/index.js');
  const { createView } = await import('../frontend/src/views/setup/plugins.js');
  let resolve;
  api.getPlugins = () => new Promise(done => { resolve = done; });
  const view = createView();
  await tick();
  api.hub = {};
  resolve({ plugins: [device] });
  await tick();
  assert.equal(view.querySelector('.pl-card'), null);
  api.getPlugins = async () => ({ plugins: [remote] });
  await view.querySelector('.pl-heading button').click();
  await tick();
  assert.equal(view.querySelector('.pl-name h3').textContent, remote.name);
  api.getPlugins = async () => ({ ok: false });
  await view.querySelector('.pl-heading button').click();
  await tick();
  assert.equal(view.querySelector('.pl-card'), null);
});

await t.check('the client passes the published digest for URL and relayed downloads', async () => {
  const { createSystemApi } = await import('../frontend/src/api/system.js');
  await checkInstallDigest(createSystemApi);
});

await t.check('the view uses the selected checksum and the refreshed inventory', async () => {
  const { api } = await import('../frontend/src/api/index.js');
  const { createView } = await import('../frontend/src/views/setup/plugins.js');
  const stats = installFixture();
  const { client } = stats;
  Object.assign(api, client);
  const view = createView();
  await tick();
  await [...view.walk()].find(n => n.tagName === 'button' && /Marketplace/.test(n.textContent)).click();
  await tick();
  const before = stats.reads;
  const update = [...view.walk()].find(n => n.tagName === 'button' && /^Update/.test(n.textContent));
  const selected = api.hub;
  api.hub = {};
  await update.click();
  assert.equal(stats.posts, 0);
  api.hub = selected;
  await update.click();
  await tick();
  assert.equal(stats.posts, 1);
  assert.equal(stats.reads, before + 1);
  assert(![...view.walk()].some(n => n.tagName === 'button' && /^Update/.test(n.textContent)));
});

t.finish();
