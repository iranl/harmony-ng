// Legacy UI: the header links to the Hub's new web app (/app/), on the chosen Hub, and hides the
// link while no Hub is chosen (Android app).
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const { HarmonyAppActivitiesState } = await import('../android-app/src/app/app_activities_state.js');
const { HarmonyClientCore } = await import('../android-app/src/api/api_core.js');
const { saveHub } = await import('../android-app/src/storage.js');
const test = makeChecker('New app link');
const link = document.createElement('a');
link.setAttribute('id', 'newAppLink');
link.style.display = 'none';
body.appendChild(link);

const app = Object.assign(Object.create(HarmonyAppActivitiesState.prototype), {
  client: Object.create(HarmonyClientCore.prototype),
  checkHealthAndVersion() {}, refreshData() {}, switchTab() {}, startHealthMonitoring() {},
  setHubStatus() {}, updateActivityBanner() {}, scanNetwork() {},
});
app.client.updateHub = function (hub) { this.baseUrl = hub ? `http://${hub.host}:${hub.port}` : ''; };

await test.check('the chosen Hub shows the link to its /app/', async () => {
  app.isNative = true;
  await saveHub({ id: 'hub1', host: '192.0.2.7', port: 8089 });
  await app.loadActiveHub();
  assert.equal(link.style.display, '');
  assert.equal(link.href, 'http://192.0.2.7:8089/app/');
});

await test.check('no Hub chosen hides the link', async () => {
  localStorage.clear();
  await app.loadActiveHub();
  assert.equal(link.style.display, 'none');
});

test.finish();
