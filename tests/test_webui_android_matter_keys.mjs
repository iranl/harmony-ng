import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports } from './webui_fake_dom.mjs';
import { rfMatter } from '../web-shared/map_guard.mjs';
import { activityOverride, bridge, devices, installMatterFixture } from './matter_fixture.mjs';

const {body} = installFakeDom();
await allowJsonImports();
const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');
const { HarmonyClient } = await import('../android-app/src/api.js');
const { setLanguage, SUPPORTED_LANGUAGES } = await import('../android-app/src/i18n.js');

const state = installMatterFixture();
const { writes } = state;
const initial = structuredClone(state.map);
const app = Object.assign(Object.create(HarmonyAppRemotesScreen.prototype), {
  client: new HarmonyClient(), selectedRemoteSlot:1, remoteSelectedActivityId:'5',
  remoteContextMode:'activity', remoteIsScreenless:true, inventory:{devices},
  activitiesData:{activities:[{id:'5',name:'Movie night'}]},
});
const elements = {};
for (const id of ['remoteActionType','remoteMatterButton','remoteMatterFields','remoteMatterHelp']) {
  const node = document.createElement(id.endsWith('Type') || id.endsWith('Button') ? 'select' : 'div');
  node.setAttribute('id',id);
  body.appendChild(node);
  elements[id] = node;
}
const {remoteActionType:type, remoteMatterButton:choice} = elements;
await app.loadRemoteMap();
assert.deepEqual(rfMatter(app.client,2),[]);
for (const {code} of SUPPORTED_LANGUAGES) {
  await setLanguage(code);
  app.selectRemoteButton('Ha2');
  assert.equal(choice.options.length,3);
  assert.ok(choice.options[1].textContent.endsWith('Reading <lights>'));
  assert.equal(choice.options[1].children.length,0);
  assert.ok(choice.options[2].textContent.endsWith('Curtains'));
  assert.ok(elements.remoteMatterHelp.textContent.length > 12);
}
await setLanguage('en');
type.value = 'matter';
app.toggleRemoteActionFields();
assert.equal(elements.remoteMatterFields.style.display,'block');
choice.value = choice.options[1].value;
app.applyRemoteMapping();
assert.equal(writes.length,0);
assert.deepEqual(app.remoteMapData.activities['5'].Ha2, activityOverride);
await app.saveAllRemoteMappings();
assert.equal(writes.length,1);
assert.deepEqual(state.map.activities['-1'], initial.activities['-1']);
await app.loadRemoteMap();
app.selectRemoteButton('Ha2');
assert.equal(type.value,'matter');
assert.equal(choice.value,choice.options[1].value);
state.plugins = [{...bridge,running:false}];
await assert.rejects(app.client.saveRFMapping(state.map,1));
for (const current of [[], state.plugins, [bridge,bridge], [{...bridge,compatible:false}]]) {
  state.plugins = current;
  const data = await app.client.getRFMapping(1);
  assert.deepEqual(rfMatter(app.client,1),[]);
  data.activities['5'].Ha2.command = 'Button2';
  await assert.rejects(app.client.saveRFMapping(data,1));
}
state.plugins = [bridge];
const bad = await app.client.getRFMapping(1);
bad.devices['42'] = {Ha2:{deviceId:'42',command:'Button1'}};
await assert.rejects(app.client.saveRFMapping(bad,1));
assert.equal(writes.length,1);
for (const node of Object.values(elements)) node.remove();
console.log('Android RF Matter keys passed in all supported languages.');
