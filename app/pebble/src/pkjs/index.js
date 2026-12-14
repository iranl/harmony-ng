/* Phone side. Only the screen model crosses Bluetooth. */
var STORE = 'hng.v1', config, demo, epoch = 0, rev = 0;
var current, inventory, activities, screen, selectItem, goBack, demoId;
var groups = [
  ['Volume', 'Louder', 'Mute', 'Quieter', '', '', ''],
  ['Playback', 'Next', 'Play/pause', 'Previous', 'Fast fwd', 'Stop', 'Rewind'],
  ['Navigate', 'Up', 'OK', 'Down', 'Left', 'Back', 'Right'],
  ['Shortcuts', 'Home', 'Menu', 'Back', 'Guide', 'Info', 'Exit']
];
var alias = {
  'Louder':'volumeup volup volumeplus volplus', 'Quieter':'volumedown voldown volumeminus volminus',
  'Mute':'mute volumemute mutetoggle', 'Play/pause':'playpause toggleplaypause playpausetoggle',
  'Play':'play', 'Pause':'pause', 'Stop':'stop', 'Next':'next nexttrack skipforward skipnext jumpforward',
  'Previous':'previous previoustrack skipback skipprevious jumpback replay',
  'Fast fwd':'fastforward ff forward scanfwd', 'Rewind':'rewind rev scanrev',
  'OK':'ok select enter confirm center directionselect', 'Back':'back return goback escape exit',
  'Home':'home mainmenu smart topmenu', 'Menu':'menu options setup', 'Guide':'guide epg tvguide',
  'Info':'info display', 'Exit':'exit cancel'
};
['Up','Down','Left','Right'].forEach(function (name) {
  alias[name] = ['direction','cursor','arrow','nav','dpad',''].map(function (s) {
    return s + name.toLowerCase();
  }).join(' ');
});

function address(value) {
  var m = /^(?:(https?):\/\/)?([a-z0-9.-]+)(?::(\d{1,5}))?\/?$/i.exec(String(value || '').trim());
  if (!m || (m[3] && (+m[3] < 1 || +m[3] > 65535))) return '';
  var host = m[2].toLowerCase(), parts = host.split('.');
  if (/^[0-9.]+$/.test(host)) {
    if (parts.length !== 4 || parts.some(function (v) { return !/^(0|[1-9]\d{0,2})$/.test(v) || +v > 255; })) return '';
    if (!/^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.)/.test(host)) return '';
  } else if (!/^[a-z0-9][a-z0-9-]*\.local$/.test(host)) return '';
  var protocol = (m[1] || 'http').toLowerCase();
  return protocol + '://' + host + ':' + (m[3] || (protocol === 'https' ? '443' : '8089'));
}

function configure() {
  var html = '<!doctype html><meta name="viewport" content="width=device-width,initial-scale=1">' +
    '<style>body{margin:32px auto;padding:0 20px;max-width:420px;background:#001c35;color:white;font:17px/1.45 system-ui}' +
    'input,button{font:inherit;width:100%;padding:12px;border:0;border-radius:10px;box-sizing:border-box;margin:6px 0 18px}' +
    'button{background:#55ffaa;color:#001c35;font-weight:bold}small{display:block;color:#c2d6e5;margin-bottom:16px}#forget{background:#23415a;color:white}</style>' +
    '<h1>Harmony-NG</h1><form id="form"><label>Hub address<input required id="host" placeholder="192.168.1.25" autocapitalize="none" value="' +
    (config ? address(config.url) : '') + '"></label><small>Use a private IPv4 address or name.local. HTTP defaults to port 8089. Use trusted Wi-Fi only. HTTP sends the token in clear text.</small>' +
    '<label>Personal access token<input type="password" id="pat" autocomplete="off" placeholder="User token"></label>' +
    '<small>Use a dedicated User token. Leave blank to keep the saved token for this address. Forget the hub first to remove it.</small>' +
    '<p id="warn" role="alert"></p><button>Connect hub</button></form><button id="forget">Forget hub and token</button>' +
    '<script>function done(v){location.href="pebblejs://close#"+encodeURIComponent(JSON.stringify(v))}' +
    'document.getElementById("form").onsubmit=function(e){e.preventDefault();var h=document.getElementById("host").value;' +
    'if(!(' + address.toString() + ')(h)){document.getElementById("warn").textContent="Check the local address and port.";return;}' +
    'done({url:h,token:document.getElementById("pat").value})};document.getElementById("forget").onclick=function(){done({forget:true})}</script>';
  Pebble.openURL('data:text/html;charset=utf-8,' + encodeURIComponent(html));
}

function deliver(message, tries) {
  var generation = epoch;
  Pebble.sendAppMessage(message, function () {}, function () {
    if (tries) setTimeout(function () {
      if (generation === epoch && message.Rev === rev) deliver(message, tries - 1);
    }, 350);
  });
}
function clip(s, n) {
  var value = String(s || '').replace(/[\x00-\x1f]/g, ' ').slice(0, n);
  return value.replace(/[\ud800-\udbff]$/, '');
}
function show(title, lines, hint, select, back, pick, holds) {
  selectItem = select;
  goBack = back;
  screen = {Rev: ++rev, Kind: holds ? 1 : 0, Title:clip(title, 22),
    Lines:lines.map(function (l) { return clip(l, 24); }).join('\n'),
    Holds:(holds || []).join('\n'), Hint:clip(hint, 22), Pick:pick || 0, Root:back ? 0 : 1};
  deliver(screen, 2);
}
function flash(s) { deliver({Rev:rev, Flash:s}, 1); }
function list(title, items, hint, choose, back, pos) {
  var base = Math.floor((pos || 0) / 6) * 6, rows = items.slice(base, base + 6);
  var end = rows.length;
  if (items.length > 6) rows.push(base + end === items.length ? 'First page' : 'More...');
  show(title, rows, hint, function (i) {
    if (i === end) {
      list(title, items, hint, choose, back, base + 6 >= items.length ? 0 : base + 6);
    } else choose(base + i);
  }, back, (pos || 0) - base);
}
function errorPage(msg) {
  show('Connection', ['Try again', 'Setup help'], msg, function (i) {
    if (i === 0) boot();
    else show('Phone settings', ['Check address', 'User token', 'Same Wi-Fi'], 'Select to retry', boot, boot);
  }, null);
}
function request(path, body, callback) {
  var id = epoch, xhr = new XMLHttpRequest(), done = false;
  function finish(problem) {
    if (id !== epoch || done) return;
    done = true;
    clearTimeout(timer);
    if (problem) return errorPage(problem);
    if (xhr.status === 401 || xhr.status === 403) return errorPage('Check token');
    if (xhr.status < 200 || xhr.status >= 300) return errorPage(xhr.status ? 'Hub error ' + xhr.status : 'Check Wi-Fi');
    var v;
    try { v = JSON.parse(xhr.responseText); } catch (e) { return errorPage('Invalid reply'); }
    if (!v || v.ok === false || v.success === false) return errorPage('Hub refused');
    callback(v);
  }
  var timer = setTimeout(function () { finish('Timed out'); xhr.abort(); }, 6500);
  try {
    xhr.open(body ? 'POST' : 'GET', config.url + '/api/' + path, true);
    if (config.token) xhr.setRequestHeader('Authorization', 'Bearer ' + config.token);
    if (body) xhr.setRequestHeader('Content-Type','application/json');
    xhr.onload = function () { finish(); };
    xhr.onerror = function () { finish('Check Wi-Fi'); };
    xhr.send(body ? JSON.stringify(body) : null);
  } catch (e) { finish('Check settings'); }
}

function boot() {
  epoch++;
  demo = false;
  if (!config) {
    show('Harmony-NG', ['Phone setup','Try demo'], 'Select to open', function (i) {
      if (!i) return show('Setup', ['Pebble app','App settings','Enter hub IP'], 'Select when ready', boot, boot, 1);
      demo = true;
      demoId = '1';
      activities = [{id:'1', name:'Movie night', deviceIds:['a','b']},
        {id:'2', name:'Watch TV', deviceIds:['b']}, {id:'3', name:'Music', deviceIds:['a']}];
      inventory = [
        {id:'a', name:'Soundbar', commands:['VolumeUp','VolumeDown','Mute','PlayPause','Next','Previous']},
        {id:'b', name:'Streamer', commands:['DirectionUp','DirectionDown','DirectionLeft','DirectionRight',
          'OK','Back','Play','Pause','Stop','Next','Previous','FastForward','Rewind','Menu','Home','Guide','Info','Exit']}];
      home();
    }, null);
    return;
  }
  request('activities', null, function (data) {
    if (!Array.isArray(data.activities)) return errorPage('No activities');
    activities = data.activities;
    if (!activities.length) return show('Empty hub', ['Refresh'], 'Add activities', boot, null);
    request('devices', null, function (d) {
      if (!Array.isArray(d.devices)) return errorPage('No devices');
      inventory = d.devices;
      home(data.currentId, data.state);
    });
  });
}

function home(active, state) {
  if (demo) active = demoId;
  current = activities.filter(function (a) { return String(a.id) === String(active); })[0];
  if (state === 1 || state === 3) return waitForChange(0);
  var names = activities.map(function (a) { return (a === current ? '* ' : '') + a.name; });
  names.push('Refresh');
  if (current) names.push('Power off');
  if (demo) names.push('End demo');
  list('Activities', names, demo ? 'DEMO' : (current ? '* Active' : 'Hub idle'), function (i) {
    var act = activities[i];
    if (act === current && act) return modes(0);
    if (act) return confirmChange(act);
    if (names[i] === 'Power off') return confirmChange(null);
    if (names[i] === 'End demo') return boot();
    refresh();
  }, demo ? boot : null, current ? activities.indexOf(current) : 0);
}
function refresh() { if (demo) home(); else boot(); }
function confirmChange(act) {
  show(act ? act.name : 'Power off?', ['Cancel', act ? 'Start activity' : 'Power off'], demo ? 'DEMO' : 'Confirm', function (i) {
    if (!i) return refresh();
    if (demo) { demoId = act ? act.id : '-1'; return home(); }
    request(act ? 'activity' : 'poweroff', act ? {activity:String(act.id)} : {}, function () { waitForChange(0); });
  }, refresh);
}
function waitForChange(step) {
  if (!step) show('Switching', ['Check status'], 'Please wait', refresh, refresh);
  if (step >= 30) return show('Still busy', ['Refresh'], 'Check the hub', refresh, refresh);
  var id = epoch;
  setTimeout(function () {
    if (epoch !== id) return;
    request('activity', null, function (v) {
      if (v.busy || v.state === 1 || v.state === 3 || v.queued != null) waitForChange(step+1);
      else home(v.activity, v.state);
    });
  }, 900);
}

function modes(pos) {
  list(current.name, groups.map(function (g) { return g[0]; }).concat(['Power off']),
    demo ? 'DEMO' : 'Remote', function (i) {
      if (i === groups.length) confirmChange(null);
      else targets(i);
    }, refresh, pos);
}
function normalize(name) {
  return String(name).toLowerCase().replace(/\+$/, 'up').replace(/-$/, 'down').replace(/[^a-z0-9]/g, '');
}
function mapping(device, group) {
  function find(label) {
    var names = (alias[label] || '').split(' '), commands = device.commands || [];
    for (var i = 0; label && i < names.length; i++) {
      for (var j = 0; j < commands.length; j++) {
        var c = commands[j];
        if (!c || c.range || normalize(c.name || c) !== names[i]) continue;
        var body = {deviceId:String(device.id), command:c.name || c, action:'tap', live:true};
        if (c.commandId) body.commandId = c.commandId;
        return {label:label, body:body};
      }
    }
    return null;
  }
  var keys = groups[group].slice(1).map(find);
  if (group === 1 && !keys[1]) {
    keys[1] = find('Play');
    keys[4] = find('Pause') || keys[4];
  }
  for (var i = 0; i < 3; i++) {
    if (!keys[i]) { keys[i] = keys[i+3]; keys[i+3] = null; }
  }
  return {device:device, keys:keys};
}
function targets(group) {
  var ids = (current.deviceIds || []).map(String);
  var choices = inventory.filter(function (device) {
    return ids.indexOf(String(device.id)) >= 0;
  }).map(function (device) { return mapping(device, group); }).filter(function (m) {
    return m.keys.some(Boolean);
  });
  function back() { modes(group); }
  function choose(i) { controls(group, choices[i], choices.length > 1 ? function () { targets(group); } : back); }
  if (!choices.length) return show(groups[group][0], ['Go back'], 'No commands', back, back);
  if (choices.length === 1) return choose(0);
  list(groups[group][0], choices.map(function (m) { return m.device.name; }), 'Pick device', choose, back);
}
function controls(group, map, back) {
  var labels = map.keys.map(function (k) { return k ? k.label : ''; });
  show(groups[group][0], labels.slice(0,3).map(function (s) { return s || '-'; }),
    (demo ? 'Demo / ' : '') + map.device.name, function (i) {
      var key = map.keys[i];
      if (!key) return flash('Unavailable');
      if (demo) return flash('Demo / ' + key.label);
      request('activity', null, function (now) {
        if (String(now.activity) !== String(current.id) || now.state !== 2 || now.busy) return refresh();
        request('ir-send', key.body, function () { flash(key.label); });
      });
    }, back, 0, labels.slice(3));
}

Pebble.addEventListener('showConfiguration', configure);
Pebble.addEventListener('webviewclosed', function (e) {
  if (!e.response || e.response === 'CANCELLED') return;
  var input;
  try {
    input = JSON.parse(e.response.charAt(0) === '{' ? e.response : decodeURIComponent(e.response));
  } catch (ex) { return; }
  if (!input) return;
  if (input.forget) {
    localStorage.removeItem(STORE);
    config = null;
  } else {
    var url = address(input.url), token = String(input.token || '').trim();
    if (!url || /[\r\n]/.test(token)) return errorPage('Check settings');
    if (!token && config && config.url === url) token = config.token;
    config = {url:url, token:token};
    localStorage.setItem(STORE, JSON.stringify(config));
  }
  boot();
});
Pebble.addEventListener('ready', function () {
  try { config = JSON.parse(localStorage.getItem(STORE)); } catch (ex) { config = null; }
  if (config && address(config.url) !== config.url) config = null;
  boot();
});
Pebble.addEventListener('appmessage', function (e) {
  var msg = e.payload;
  if (msg.Event === 2 || !screen) return boot();
  if (msg.Rev !== rev) return deliver(screen, 1);
  if (msg.Event === 1) { if (goBack) goBack(); else boot(); }
  else selectItem(msg.Pick);
});
