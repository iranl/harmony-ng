import assert from 'node:assert/strict';
import { mapFixture } from './map_fixture.mjs';

export const bridge = { id:'harmony-matter', enabled:true, running:true };
export const devices = [{id:'1', name:'TV', commands:['PowerOn']}, {
  id:'42', name:'Matter buttons', plugin:bridge.id, commands:[
    { name:'Button1', id:'first', plugin:bridge.id, transport:'plugin', label:'Reading <lights>' },
    { name:'Button2', keyCode:'PLUGIN:harmony-matter:Button2', label:'Curtains' },
    { name:'Button3', keyCode:'PLUGIN:other:Button3' }, {name:'Button08'}, {name:'Button8'},
    { name:'Button4' }, {name:'Button4'}, {name:'PowerOn'}
  ]
}];
export const activityOverride = {
  type:'command',action:'device_cmd',deviceId:'42',command:'Button1',commandId:'first',
  plugin:bridge.id,transport:'plugin'
};

export function installMatterFixture() {
  const state = {
    plugins: [bridge], writes: [],
    map: { activities: { '-1': { Ha3: { deviceId: '1', command: 'PowerOn' } } }, devices: {} },
  };
  globalThis.fetch = async (url, options = {}) => {
    const path = new URL(url,'http://fixture').pathname;
    if (options.method === 'POST') {
      assert.equal(path, '/api/rf-mapping-save');
      state.writes.push(JSON.parse(options.body));
      state.map = structuredClone(state.writes.at(-1));
      return Response.json({ok:true});
    }
    if (path === '/api/plugins') return Response.json({plugins: state.plugins});
    if (path === '/api/rf-mapping') return Response.json(state.map);
    if (path === '/api/devices') return Response.json({devices});
    return Response.json(mapFixture(path, devices));
  };
  return state;
}
