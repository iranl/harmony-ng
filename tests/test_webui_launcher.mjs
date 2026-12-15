// Coverage of the home screen without a browser or a live Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

installFakeDom();
await allowJsonImports();
globalThis.location.hash = '';
globalThis.fetch = async () => { throw new Error('no network in this test'); };
const { renderLauncher } = await import('../android-app/src/app/launcher.js');
const { HarmonyApp } = await import('../android-app/src/app.js');
const { setLanguage, getCurrentLanguage, TRANSLATIONS } = await import('../android-app/src/i18n.js');
const t = makeChecker('Web console launcher');

await t.check('only English at startup, later choices win over slow packs', async () => {
  assert.deepEqual(Object.keys(TRANSLATIONS), ['en']);
  const pending = setLanguage('it');
  await setLanguage('en');
  await pending;
  assert.equal(getCurrentLanguage(), 'en');
  await setLanguage('de');
  assert.equal(getCurrentLanguage(), 'de');
  await setLanguage('en');
});

await t.check('render only visible devices, escape names, open a remote without starting an activity', async () => {
  const calls = [];
  const app = {
    userRole: 'user', inventory: { devices: [
      { id: '5', name: 'Kitchen <TV>', model: 'TV <model>', manufacturer: '<maker>', icon: '<icon>', type: null }, { id: '6', name: 'Hidden', hideInDevicesTab: true },
    ] },
    activitiesData: {},
    switchTab: tab => calls.push(tab), startActivity: id => calls.push(id),
  };
  const root = document.createElement('div');
  const container = { firstElementChild: root };
  renderLauncher(container, app, [{id: '9', name: '<Film>', type: 'movie'}]);
  assert.doesNotMatch(container.innerHTML, /Hidden|data-manage|<Film>|<TV>|<model>|<maker>|<icon>/);
  assert.match(container.innerHTML, /Kitchen &lt;TV&gt;/);
  const select = dataset => root.fire('click', {target: {closest: () => ({dataset})}});
  await select({device:'5'});
  assert.equal(app.selectedDeviceId, '5');
  await select({manage:'ir'});
  await select({actId:'9'});
  app.activitiesData.isTransitioning = true;
  await select({actId:'9'});
  assert.deepEqual(calls, ['control','9']);
});

await t.check('one shared status and plugin read at boot, no duplicate WebSocket refresh', async () => {
  const app = new HarmonyApp();
  app.loadingHub = true;
  app.sleepTimerUnsupported = true;
  app.checkBanners = () => {};
  const paths = [];
  app.client.request = async path => {
    paths.push(path);
    if (path === '/api/status') return {activity:'4'};
    if (path === '/api/activities') return {activities:[{id:'4',name:'Music'}]};
    if (path === '/api/plugins') return {plugins:[]};
    return {devices:[]};
  };
  app.client.onWsStatus(true);
  await app.refreshData();
  assert.equal(app.activitiesData.currentName, 'Music');
  assert.deepEqual(paths.sort(), ['/api/activities','/api/inventory','/api/plugins','/api/status']);
});

t.finish();
