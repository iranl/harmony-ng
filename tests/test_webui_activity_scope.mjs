// Regression test for issue #473:
// - Activity default layouts and Commands tab must scope to the activity's devices.
// - Keyboard tab must pass the BT device target address to sendBtKey/sendBtText.
// - Companion remote mapping must not expose the unimplemented Run Sequence option.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

installFakeDom();
await allowJsonImports();

const { getRemoteLayout, saveRemoteLayout } = await import('../android-app/src/storage.js');
const { RemoteEngineViews } = await import('../android-app/src/remote/engine_views.js');

const t = makeChecker('Web UI activity scope, BT target & Run Sequence (issue #473)');

const tv = { id: '1', name: 'Living Room TV', type: 'Television' };
const fireTv = { id: '2', name: 'Fire TV', type: 'Streaming', bdaddr: 'AA:BB:CC:DD:EE:FF' };
const cable = { id: '3', name: 'Cable Box', type: 'CableBox' };
const allDevices = [tv, fireTv, cable];

const commandsMap = {
  '1': ['PowerToggle', 'InputNext', 'VolumeUp', 'VolumeDown', 'Mute'],
  '2': ['DirectionUp', 'DirectionDown', 'DirectionLeft', 'DirectionRight', 'Select', 'Home'],
  '3': ['DirectionUp', 'DirectionDown', 'DirectionLeft', 'DirectionRight', 'Select', 'Guide', 'ChannelUp', 'ChannelDown'],
};

function makeEngine(scope, target) {
  const engine = Object.create(RemoteEngineViews.prototype);
  Object.assign(engine, {
    currentScope: scope,
    currentTarget: target,
    availableDevices: allDevices,
    deviceCommandsMap: commandsMap,
    cmdSearchFilter: '',
    editMode: false,
    client: null,
  });
  return engine;
}

await t.check('generateDefaultLayout scopes activity buttons to target.deviceIds', () => {
  const actFire = { id: '10', name: 'Watch Fire TV', deviceIds: ['1', '2'] };
  const actCable = { id: '20', name: 'Watch Cable', deviceIds: ['1', '3'] };

  const layoutFire = makeEngine('activity', actFire).generateDefaultLayout('activity', actFire, allDevices, commandsMap);
  const layoutCable = makeEngine('activity', actCable).generateDefaultLayout('activity', actCable, allDevices, commandsMap);

  const fireDevIds = new Set(layoutFire.grid.filter(Boolean).map(b => b.deviceId));
  const cableDevIds = new Set(layoutCable.grid.filter(Boolean).map(b => b.deviceId));

  assert.equal(fireDevIds.has('3'), false, 'Fire TV activity must not include Cable Box commands');
  assert.equal(fireDevIds.has('2'), true, 'Fire TV activity must include Fire TV commands');
  assert.equal(cableDevIds.has('2'), false, 'Cable activity must not include Fire TV commands');
  assert.equal(cableDevIds.has('3'), true, 'Cable activity must include Cable Box commands');
  assert.notDeepEqual(layoutFire.grid, layoutCable.grid, 'Different activities must not be identical clones');
});

await t.check('a saved all-devices default is made again, an edited layout stays', async () => {
  const act = { id: '30', name: 'Watch Fire TV', deviceIds: ['1', '2'] };
  const engine = makeEngine('activity', act);
  const devIds = (layout) => [...new Set(layout.grid.filter(Boolean).map(b => b.deviceId))].sort();
  // what the old version saved on the first visit (through JSON, as the storage does)
  const oldDefault = () => JSON.parse(JSON.stringify(
    engine.generateDefaultLayout('activity', { id: '30', name: 'Watch Fire TV' }, allDevices, commandsMap)));
  assert.deepEqual(devIds(oldDefault()), ['1', '2', '3']);

  await saveRemoteLayout('activity', '30', oldDefault());
  assert.deepEqual(devIds(await engine.loadLayout('activity', act, allDevices, commandsMap)), ['1', '2']);
  assert.deepEqual(devIds(await getRemoteLayout('activity', '30')), ['1', '2'], 'the new one is saved');

  // a Cable Box button added by hand, and one button removed: both stay
  for (const edit of [
    (g) => { g[35] = { id: 'x', deviceId: '3', command: 'Guide', label: 'My guide', variant: '' }; },
    (g) => { g[g.findIndex(Boolean)] = null; },
  ]) {
    const edited = oldDefault();
    edit(edited.grid);
    await saveRemoteLayout('activity', '30', edited);
    const loaded = await engine.loadLayout('activity', act, allDevices, commandsMap);
    assert.deepEqual(loaded.grid, edited.grid);
  }
});

await t.check('renderAllCommandsView only lists commands for activity devices', () => {
  const actFire = { id: '10', name: 'Watch Fire TV', deviceIds: ['1', '2'] };
  const engine = makeEngine('activity', actFire);
  const view = engine.renderAllCommandsView();
  const text = view.textContent || '';
  assert.equal(text.includes('Fire TV'), true);
  assert.equal(text.includes('Living Room TV'), true);
  assert.equal(text.includes('Cable Box'), false);
});

await t.check('getBluetoothTarget resolves BT address from device fields', () => {
  const engine = makeEngine('activity', { id: '10', name: 'Watch Fire TV', deviceIds: ['1', '2'] });
  assert.equal(engine.getBluetoothTarget(fireTv), 'AA:BB:CC:DD:EE:FF');
  assert.equal(engine.getBluetoothTarget({ btHost: '11:22:33:44:55:66' }), '11:22:33:44:55:66');
  assert.equal(engine.getBluetoothTarget({ mac: '77:88:99:AA:BB:CC' }), '', 'a network MAC is no Bluetooth host');
  assert.equal(engine.getBluetoothTarget(null), '');
});

await t.check('Companion remote action type does not expose unimplemented Run Sequence option', () => {
  const html = fs.readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
  const selectMatch = html.match(/<select id="remoteActionType"[\s\S]*?<\/select>/);
  assert.ok(selectMatch, 'remoteActionType select exists');
  assert.equal(selectMatch[0].includes('value="sequence"'), false);
});

t.finish();
