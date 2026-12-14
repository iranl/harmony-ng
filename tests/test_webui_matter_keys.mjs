// Run the actual Android dialog and modular browser editor on a loopback-free fixture.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, buttonByText } from './webui_fake_dom.mjs';
import { mapFixture } from './map_fixture.mjs';
import { rfMatter } from '../web-shared/map_guard.mjs';

const {body} = installFakeDom();
await allowJsonImports();
const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');
const { HarmonyClient } = await import('../android-app/src/api.js');
const { createButtonEditor } = await import('../frontend/src/views/setup/remote-buttons.js');
const { setLanguage, SUPPORTED_LANGUAGES } = await import('../android-app/src/i18n.js');
const bridge = { id:'harmony-matter', enabled:true, running:true };
const devices = [{id:'1', name:'TV', commands:['PowerOn']}, {
  id:'42', name:'Matter buttons', plugin:bridge.id, commands:[
    { name:'Button1', id:'first', plugin:bridge.id, transport:'plugin', label:'Reading <lights>' },
    { name:'Button2', keyCode:'PLUGIN:harmony-matter:Button2', label:'Curtains' },
    { name:'Button3', keyCode:'PLUGIN:other:Button3' }, {name:'Button08'}, {name:'Button8'},
    { name:'Button4' }, {name:'Button4'}, {name:'PowerOn'}
  ]
}];
let plugins = [bridge];
const initial = {activities:{'-1':{Ha3:{deviceId:'1',command:'PowerOn'}}},devices:{}};
let map = structuredClone(initial);
const writes = [];
globalThis.fetch = async (url, options = {}) => {
  const path = new URL(url,'http://fixture').pathname;
  if (options.method === 'POST') {
    assert.equal(path, '/api/rf-mapping-save');
    writes.push(JSON.parse(options.body));
    map = structuredClone(writes.at(-1));
    return Response.json({ok:true});
  }
  if (path === '/api/plugins') return Response.json({plugins});
  if (path === '/api/rf-mapping') return Response.json(map);
  if (path === '/api/devices') return Response.json({devices});
  return Response.json(mapFixture(path, devices));
};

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
assert.deepEqual(app.remoteMapData.activities['5'].Ha2, {
  type:'command',action:'device_cmd',deviceId:'42',command:'Button1',commandId:'first',
  plugin:bridge.id,transport:'plugin'
});
await app.saveAllRemoteMappings();
assert.equal(writes.length,1);
assert.deepEqual(map.activities['-1'], initial.activities['-1']);
await app.loadRemoteMap();
app.selectRemoteButton('Ha2');
assert.equal(type.value,'matter');
assert.equal(choice.value,choice.options[1].value);
plugins = [{...bridge,running:false}];
await assert.rejects(app.client.saveRFMapping(map,1));
for (const state of [[], plugins, [bridge,bridge], [{...bridge,compatible:false}]]) {
  plugins = state;
  const data = await app.client.getRFMapping(1);
  assert.deepEqual(rfMatter(app.client,1),[]);
  data.activities['5'].Ha2.command = 'Button2';
  await assert.rejects(app.client.saveRFMapping(data,1));
}
plugins = [bridge];
const bad = await app.client.getRFMapping(1);
bad.devices['42'] = {Ha2:{deviceId:'42',command:'Button1'}};
await assert.rejects(app.client.saveRFMapping(bad,1));
assert.equal(writes.length,1);
for (const node of Object.values(elements)) node.remove();
const editor = createButtonEditor();
body.appendChild(editor.element);
await editor.load(1);
const select = [...editor.element.walk()].find(n => n.tagName === 'select' && n.options.some(o => o.value === 'matter:1'));
assert.ok(select);
assert.match(select.options.find(o => o.value === 'matter:1').textContent,/Curtains/);
select.value = 'matter:1';
await select.fire('change');
await buttonByText(editor.element,'Save to Hub').fire('click');
assert.equal(writes.length,2);
assert.ok(Object.values(map.activities['-1']).some(b => b.command === 'Button2' && b.deviceId === '42'));
assert.equal(map.activities['5'].Ha2.commandId,'first');
console.log('Android and modular RF Matter keys passed. All supported languages, two verified saves, no control requests.');
