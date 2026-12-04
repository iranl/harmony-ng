// Legacy web UI, the sleep timer next to Power Off (issue #338): hidden while the Hub is off and
// on a Hub without /api/sleep-timer; while an activity runs, a list of durations, and while a timer
// runs its first entry shows the time left with a cancel entry; a pick posts the minutes; the
// sleep_timer WebSocket event updates it.
// Runs in Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();

const { HarmonyAppActivitiesState } = await import('../android-app/src/app/app_activities_state.js');
const t = makeChecker('Web UI sleep timer next to Power Off');

const sel = document.createElement('select');
sel.setAttribute('id', 'bannerSleepTimer');
body.appendChild(sel);

function makeApp(currentId = '1') {
  const app = Object.create(HarmonyAppActivitiesState.prototype);
  app.activitiesData = { currentId, activities: [{ id: '1', name: 'Kodi TV' }] };
  app.posts = [];
  app.client = {
    getSleepTimer: async () => ({ active: false, activity: null, minutes: null, endsAt: null, remainingS: null }),
    setSleepTimer: async (m) => {
      app.posts.push(m);
      return m ? { active: true, activity: '1', minutes: m, remainingS: m * 60 } : { active: false };
    },
  };
  delete sel.dataset.bound;
  delete sel.dataset.key;
  delete sel.dataset.stale;
  sel.listeners = {};
  return app;
}

const shown = () => sel.style.display !== 'none';

await t.check('hidden while the Hub is off', async () => {
  const app = makeApp('-1');
  app.updateSleepTimerControl();
  assert.equal(shown(), false);
});

await t.check('an activity runs: the durations, no cancel entry', async () => {
  const app = makeApp('1');
  await app.loadSleepTimer();
  assert.equal(shown(), true);
  assert.match(sel.innerHTML, /value="15"/);
  assert.match(sel.innerHTML, /value="240"/);
  assert.doesNotMatch(sel.innerHTML, /value="0"/);
  assert.equal(sel.classList.contains('active'), false);
});

await t.check('a pick posts the minutes and shows the time left', async () => {
  const app = makeApp('1');
  await app.loadSleepTimer();
  sel.value = '30';
  await sel.fire('change');
  assert.deepEqual(app.posts, [30]);
  assert.match(sel.innerHTML, /30 min/);
  assert.match(sel.innerHTML, /value="0"/, 'a cancel entry while it runs');
  assert.equal(sel.classList.contains('active'), true);
  clearInterval(app.sleepTimerTick);
});

await t.check('the cancel entry posts 0', async () => {
  const app = makeApp('1');
  app.setSleepTimerState({ active: true, activity: '1', minutes: 60, remainingS: 3000 });
  assert.match(sel.innerHTML, /50 min/);
  sel.value = '0';
  await sel.fire('change');
  assert.deepEqual(app.posts, [0]);
  assert.equal(sel.classList.contains('active'), false);
});

await t.check('the sleep_timer event updates the control', async () => {
  const app = makeApp('1');
  app.setSleepTimerState({ type: 'sleep_timer', active: true, activity: '1', minutes: 90, remainingS: 59, reason: 'warning' });
  assert.match(sel.innerHTML, /1 min/, 'the last minute shows as 1 min');
  app.setSleepTimerState({ type: 'sleep_timer', active: false, reason: 'expired' });
  assert.equal(sel.classList.contains('active'), false);
  assert.doesNotMatch(sel.innerHTML, /value="0"/);
  clearInterval(app.sleepTimerTick);
});

await t.check('a Hub without /api/sleep-timer hides it', async () => {
  const app = makeApp('1');
  app.client.getSleepTimer = async () => { throw Object.assign(new Error('404'), { status: 404 }); };
  await app.loadSleepTimer();
  assert.equal(shown(), false);
  assert.equal(app.sleepTimerUnsupported, true);
});

await t.check('any other failure keeps the control and the next read fills it', async () => {
  for (const err of [new Error('network'), Object.assign(new Error('500'), { status: 500 }),
                     Object.assign(new Error('401'), { status: 401 })]) {
    const app = makeApp('1');
    app.client.getSleepTimer = async () => { throw err; };
    await app.loadSleepTimer();
    assert.equal(shown(), true, err.message);
    assert.ok(!app.sleepTimerUnsupported, err.message);
    app.client.getSleepTimer = async () => ({ active: true, activity: '1', minutes: 30, remainingS: 1500 });
    await app.loadSleepTimer();
    assert.match(sel.innerHTML, /25 min/, err.message);
    clearInterval(app.sleepTimerTick);
  }
});

await t.check('an older Hub that answers 403 or 405 for the unknown route hides it too', async () => {
  for (const status of [403, 405]) {
    const app = makeApp('1');
    app.client.getSleepTimer = async () => { throw Object.assign(new Error(String(status)), { status }); };
    await app.loadSleepTimer();
    assert.equal(shown(), false, String(status));
    assert.equal(app.sleepTimerUnsupported, true, String(status));
  }
});

await t.check('the list is rebuilt only when it changes, and not while it is open', async () => {
  const app = makeApp('1');
  app.setSleepTimerState({ active: true, activity: '1', minutes: 60, remainingS: 3000 });
  sel.innerHTML += '<!--mark-->';
  app.updateSleepTimerControl();          /* an activity_state event: nothing changed */
  assert.match(sel.innerHTML, /mark/, 'unchanged: not rebuilt');
  const prev = Object.getOwnPropertyDescriptor(document, 'activeElement');
  Object.defineProperty(document, 'activeElement', { configurable: true, get: () => sel });
  try {
    app.setSleepTimerState({ active: true, activity: '1', minutes: 60, remainingS: 59, reason: 'warning' });
    assert.match(sel.innerHTML, /mark/, 'open: not rebuilt under the finger');
    assert.match(sel.innerHTML, /50 min/);
  } finally {
    if (prev) Object.defineProperty(document, 'activeElement', prev);
    else delete document.activeElement;
  }
  await sel.fire('blur');
  assert.doesNotMatch(sel.innerHTML, /mark/, 'closed: the change is drawn');
  assert.match(sel.innerHTML, /1 min/);
  clearInterval(app.sleepTimerTick);
});

await t.check('a pick on a desktop browser (the select keeps focus) shows the answer at once', async () => {
  for (const fail of [false, true]) {
    const app = makeApp('1');
    await app.loadSleepTimer();
    if (fail) app.client.setSleepTimer = async () => { throw new Error('boom'); };
    let focused = true;
    const prev = Object.getOwnPropertyDescriptor(document, 'activeElement');
    Object.defineProperty(document, 'activeElement', { configurable: true, get: () => (focused ? sel : null) });
    const blur = sel.blur;
    sel.blur = () => { focused = false; };
    try {
      sel.value = '60';
      await sel.fire('change');
    } finally {
      sel.blur = blur;
      if (prev) Object.defineProperty(document, 'activeElement', prev);
      else delete document.activeElement;
    }
    assert.equal(focused, false, 'the list let go of the focus');
    assert.equal(sel.value, '', 'it no longer reads the picked entry');
    if (fail) assert.doesNotMatch(sel.innerHTML, /Off in|min left|value="0"/, 'a failed pick shows no timer');
    else assert.match(sel.innerHTML, /60 min|1 h/, 'the time left is drawn');
    clearInterval(app.sleepTimerTick);
  }
});

const { HarmonyAppCore } = await import('../android-app/src/app/app_core.js');

await t.check('a WebSocket reconnect reads the state again; the snapshot carries it too', async () => {
  const app = makeApp('1');
  for (const m of ['loadSleepTimer', 'setSleepTimerState', 'updateSleepTimerControl', 'sleepTimerLeftMinutes']) {
    app[m] = HarmonyAppActivitiesState.prototype[m];
  }
  app.setupWebSocket = HarmonyAppCore.prototype.setupWebSocket;
  Object.assign(app, { recordSuccess() {}, setHubStatus() {}, pollHubHealth() {}, refreshData() {},
                       inventory: { devices: [{}] } });
  app.setupWebSocket();
  /* a timer started while the WebSocket was down: its event was missed */
  app.client.getSleepTimer = async () => ({ active: true, activity: '1', minutes: 60, remainingS: 3000 });
  app.client.onWsStatus(true);
  await new Promise(r => setTimeout(r, 0));
  assert.match(sel.innerHTML, /50 min/);
  app.client.onWsMessage({ type: 'snapshot', sleep_timer: { active: false } });
  assert.equal(sel.classList.contains('active'), false);
  clearInterval(app.sleepTimerTick);
});

const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');
const editor = Object.create(HarmonyAppRemotesScreen.prototype);

await t.check('key editor: the Sleep Timer screen is the default, a binding without minutes', async () => {
  assert.deepEqual(editor.sleepTimerBinding('menu'), { type: 'sleep_timer', action: 'sleep_timer' });
  assert.deepEqual(editor.sleepTimerBinding('60'), { type: 'sleep_timer', action: 'sleep_timer', minutes: 60 });
  assert.deepEqual(editor.sleepTimerBinding('0'), { type: 'sleep_timer', action: 'sleep_timer', minutes: 0 });
  const html = editor.sleepTimerOptionsHtml(undefined);
  assert.match(html, /<option value="menu" selected>/);
  assert.match(editor.sleepTimerOptionsHtml(90), /<option value="90" selected>/);
  assert.match(editor.sleepTimerOptionsHtml(0), /<option value="0" selected>/);
});

await t.check('a screen button leaving the Sleep Timer target drops the label and icon it got', async () => {
  const auto = editor.dropSleepTimerDefaults({ label: 'Sleep Timer', icon: 'footermenu_sleeptimer.png' });
  assert.equal(auto.label, undefined);
  assert.equal(auto.icon, undefined);
  const own = editor.dropSleepTimerDefaults({ label: 'Noapte', icon: 'tv.png' });
  assert.deepEqual(own, { label: 'Noapte', icon: 'tv.png' }, 'what the user set stays');
});

t.finish();
process.exit(0);
