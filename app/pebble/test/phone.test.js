const fs = require('node:fs');
const vm = require('node:vm');
const test = require('node:test');
const assert = require('node:assert/strict');
const source = fs.readFileSync(process.argv[2] || 'src/pkjs/index.js', 'utf8');
const hub = '192.168.1.25', secret = 'pat_dummy_only';

function app() {
  const events = {}, storage = {}, timers = new Map(), calls = [], messages = [];
  const data = {
    activities: {currentId: '1', state: 2, activities: [
      {id:1, name:'Movies', deviceIds:[101,'102']}, {id:'2', name:'Radio', deviceIds:['101']}
    ]},
    devices: {devices:[
      {id:'100', name:'Outside activity', commands:['VolumeUp']},
      {id:'101', name:'Amp', commands:[{name:'Vol+'}, {name:'Vol-'}, {name:'Mute'}]},
      {id:102, name:'Box', commands:['DirectionUp','CursorLeft','DirectionRight','Down','Select','Return',
        'Play','Pause','FastForward','Rewind','Previous','Next','Home','Menu']}
    ]},
    activity:{activity:'1',state:2,busy:false,queued:null}
  };
  let seq = 0, page, status = 200;
  class XHR {
    open(method,url) { this.method = method; this.url = url; this.headers = {}; }
    setRequestHeader(name,value) { this.headers[name] = value; }
    send(body) {
      this.body = JSON.parse(body);
      calls.push(this);
      this.status = status;
      this.responseText = JSON.stringify(this.method === 'POST' ? {success:true} : data[this.url.split('/').pop()]);
      this.onload();
    }
  }
  vm.runInNewContext(source, {
    Pebble:{
      addEventListener(name, fn) { events[name] = fn; },
      sendAppMessage(m, ok) { messages.push(JSON.parse(JSON.stringify(m))); ok(); },
      openURL(u) { page = decodeURIComponent(u.slice(u.indexOf(',')+1)); }
    },
    localStorage:{
      getItem:k=>storage[k] || null,
      setItem:(k,v)=>storage[k]=v,
      removeItem:k=>delete storage[k]
    },
    XMLHttpRequest:XHR,
    setTimeout(fn) { timers.set(++seq,fn); return seq; },
    clearTimeout(i) { timers.delete(i); }
  });
  events.ready();
  function save(o) { events.webviewclosed({response:encodeURIComponent(JSON.stringify(o))}); }
  return {data, calls, events, storage, messages, save,
    connect(){ save({url:hub, token:secret}); },
    page(){ events.showConfiguration(); return page; },
    get last(){ return messages.at(-1); },
    click(Pick,Event=0,Rev=this.last.Rev){ events.appmessage({payload:{Event,Rev,Pick}}); },
    back(){this.click(0,1);},
    fail(code){status=code;},
    tick(){const [id,fn]=timers.entries().next().value; timers.delete(id); fn();}
  };
}
test('demo works entirely offline, supports holds and returns to setup', () => {
  const a=app();
  a.click(1); a.click(0); a.click(2); a.click(5);
  assert.match(a.last.Flash,/Right/);
  a.back(); a.back(); a.back();
  assert.equal(a.last.Title,'Harmony-NG');
  assert.equal(a.calls.length,0);
});
test('settings form runs, accepts a LAN hub and keeps the saved token out of HTML and watch messages', () => {
  const a=app(), els={form:{},forget:{},host:{value:hub},pat:{value:secret}};
  const location={};
  vm.runInNewContext(a.page().match(/<script>([\s\S]+)<\/script>/)[1],
    {document:{getElementById:k=>els[k]},location});
  els.form.onsubmit({preventDefault(){}});
  a.events.webviewclosed({response:location.href.split('#')[1]});
  assert.equal(a.last.Title,'Activities');
  assert.equal(a.calls[0].url,'http://'+hub+':8089/api/activities');
  assert.equal(a.calls[0].headers.Authorization,'Bearer '+secret);
  assert.ok(!JSON.stringify(a.messages).includes(secret));
  assert.ok(!a.page().includes(secret));
  a.save({url:hub,token:''});
  assert.equal(a.calls.at(-1).headers.Authorization,'Bearer '+secret);
  a.save({url:'other.local',token:''});
  assert.equal(a.calls.at(-1).headers.Authorization,undefined);
  a.save({forget:true});
  assert.deepEqual(a.storage,{});
});
test('invalid addresses never receive credentials', () => {
  for(const url of ['https://example.org','10.0.0.1@evil.com','127.0.0.1','192.168.0.300','10.0.0.1:99999','192.168.1.2/bad']) {
    const a=app(); a.save({url,token:secret}); assert.equal(a.calls.length,0);
  }
});
test('volume is scoped to the activity and a real tap uses ir-send', () => {
  const a=app(); a.connect(); a.click(0); a.click(0); a.click(0);
  assert.equal(a.calls.at(-1).method,'POST');
  assert.ok(a.calls.at(-1).url.endsWith('/api/ir-send'));
  assert.deepEqual(a.calls.at(-1).body,{deviceId:'101',command:'Vol+',action:'tap',live:true});
  a.click(1); assert.equal(a.calls.at(-1).body.command,'Mute');
  a.click(2); assert.equal(a.calls.at(-1).body.command,'Vol-');
});
test('navigation, playback, shortcuts and device chooser', () => {
  const a=app();
  a.data.devices.devices[2].commands.push('VolumeUp');
  a.connect(); a.click(0); a.click(0);
  assert.equal(a.last.Lines,'Amp\nBox');
  a.click(1); a.click(0); assert.equal(a.calls.at(-1).body.deviceId,'102');
  a.back(); a.back();
  for(const [idx,actions] of [[1,['Next','Play','Previous','FastForward','Pause','Rewind']],
      [2,['DirectionUp','Select','Down','CursorLeft','Return','DirectionRight']],[3,['Home','Menu','Return']]]) {
    a.click(idx);
    actions.forEach((cmd,key)=>{a.click(key); assert.equal(a.calls.at(-1).body.command,cmd);});
    a.back();
  }
});
test('activity changes require confirmation and poll until settled', () => {
  const a=app(); a.connect(); a.click(1);
  assert.equal(a.calls.length,2);
  a.click(1); assert.deepEqual(a.calls.at(-1).body,{activity:'2'});
  a.data.activity.busy=true; a.tick();
  assert.equal(a.last.Title,'Switching');
  a.data.activity={activity:'2',state:2}; a.tick();
  assert.equal(a.last.Pick,1);
  a.click(3); assert.equal(a.last.Title,'Power off?');
  a.click(1); assert.ok(a.calls.at(-1).url.endsWith('/api/poweroff'));
  a.data.activity={activity:'-1',state:0}; a.tick();
  assert.equal(a.last.Hint,'Hub idle');
});
test('stale watch screen and remote activity changes do not send taps', () => {
  const a=app(); a.connect(); const old=a.last.Rev;
  a.click(0); a.click(0); a.click(0,0,old);
  a.data.activity.activity='2';
  a.click(0);
  assert.equal(a.last.Title,'Activities');
  assert.ok(!a.calls.some(c=>c.method==='POST'));
});
test('expired token prompts recovery without replaying a command', () => {
  const a=app(); a.connect(); a.click(0); a.click(0); a.fail(401); a.click(1);
  assert.equal(a.last.Hint,'Check token');
  a.fail(200); a.click(0);
  assert.equal(a.last.Title,'Activities');
  assert.ok(!a.calls.some(c=>c.method==='POST'));
});
test('paged lists preserve order and allow returning to page one', () => {
  const a=app();
  for (let i=3;i<14;i++) a.data.activities.activities.push({id:i,name:'TV '+i,deviceIds:[]});
  a.connect(); a.click(6); assert.match(a.last.Lines,/TV 7/);
  a.click(6); assert.match(a.last.Lines,/First page/);
  a.click(3); assert.match(a.last.Lines,/Movies/);
});
