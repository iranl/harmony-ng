// Development builds in the legacy web UI (android-app/src/dev_builds.js and the update card of
// app_remotes_rf.js): the build picker shows pull request titles as text (a title with HTML stays
// text), the select maps to the Hub's request bodies, the Hub answers "is there an update" on a
// development channel or build (a way back to a release is a lower version), and the channel
// options say why they are off. Node with a stand-in DOM: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, allowJsonImports } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
globalThis.location.hash = '';
globalThis.fetch = async () => new Response('{}', { status: 200, headers: { 'Content-Type': 'application/json' } });

const checker = makeChecker('Web UI development builds');
const check = (name, fn) => checker.check(name, fn);
const dev = await import('../android-app/src/dev_builds.js');
const fmt = (k, p) => `${k}:${JSON.stringify(p)}`;

await check('a pull request title is shown as text, never as HTML', () => {
  const sel = document.createElement('select');
  const n = dev.fillDevBuildSelect(sel, [
    { kind: 'pr', channel: 'pr:317', pr: 317, title: '<img src=x onerror=alert(1)>', version: '4.0.0.58', sha: 'abcdef0123' },
    { kind: 'nightly', channel: 'nightly', version: '4.0.0.57' },
    { kind: 'branch', channel: 'branch:fix-x', branch: 'fix/x', folder: 'fix-x', version: '4.0.0.59' },
    { kind: 'pr', channel: 'pr:0', version: '4.0.0.60' },
  ], fmt, 'branch:fix-x');
  assert.equal(n, 2, 'the nightly and a bad channel are not in the picker');
  assert.equal(sel.innerHTML, '', 'no HTML written');
  const opts = sel.options;
  assert.equal(opts[0].value, 'pr:317');
  assert.ok(opts[0].textContent.includes('<img src=x onerror=alert(1)>'), 'the title is the text itself');
  assert.equal(opts[0].children.length, 0, 'no element made of the title');
  assert.ok(opts[1].selected, 'the selected channel is preselected');
});

await check('select and picker values become request bodies', () => {
  assert.deepEqual(dev.channelRequest('nightly'), { channel: 'nightly' });
  assert.deepEqual(dev.channelRequest('pr:317'), { channel: 'pr', pr: 317 });
  assert.deepEqual(dev.channelRequest('branch:fix-x'), { channel: 'branch', branch: 'fix-x' });
  for (const bad of ['pr:0', 'pr:0317', 'branch:../x', 'branch:a..b', 'dev', '', 'pr: 1']) {
    assert.equal(dev.channelRequest(bad), null, bad);
  }
  assert.equal(dev.channelSelectValue({ channel: 'pr' }), 'dev');
  assert.equal(dev.channelSelectValue({ channel: 'branch' }), 'dev');
  assert.equal(dev.channelSelectValue({ channel: 'nightly' }), 'nightly');
  assert.equal(dev.channelSelectValue({ channel: 'weird' }), 'stable');
});

await check('the Hub answers on a development channel or build', () => {
  assert.equal(dev.devInvolved({ channel: 'stable', current_version: '4.0.0' }), false);
  assert.equal(dev.devInvolved({ channel: 'nightly', current_version: '4.0.0' }), true);
  assert.equal(dev.devInvolved({ channel: 'stable', current_version: '4.0.0.57' }), true, 'a dev build on stable: the way back');
  assert.equal(dev.devInvolved({ channel: 'stable', build: { dev: true } }), true);
});

await check('no way back yet: said instead of "up to date"', () => {
  const tf = (k, p) => `${k}:${JSON.stringify(p)}`;
  assert.equal(dev.noWayBackText({ channel: 'stable', current_version: '4.1.0.57', update_available: false }, tf),
    'update_no_way_back:{"version":"4.1.0.57","base":"4.1.0"}', 'a development build on stable, nothing offered');
  assert.ok(dev.noWayBackText({ channel: 'beta', current_version: 'v4.1.0.57', update_available: false }, tf), 'on beta too');
  assert.equal(dev.noWayBackText({ channel: 'stable', current_version: '4.1.0.57', update_available: true }, tf), '', 'something offered');
  assert.equal(dev.noWayBackText({ channel: 'stable', current_version: '4.0.5', update_available: false }, tf), '', 'a release');
  assert.equal(dev.noWayBackText({ channel: 'nightly', current_version: '4.1.0.57', update_available: false }, tf), '', 'a development channel');
});

await check('installed build in words', () => {
  assert.equal(dev.installedBuildText({ dev: false }, fmt), '');
  assert.ok(dev.installedBuildText({ dev: true, kind: 'pr', pr: 317, version: '4.0.0.58', commit: 'abc' }, fmt).includes('update_dev_build_pr'));
});

// the update card of the legacy UI
const { HarmonyAppRemotesRf } = await import('../android-app/src/app/app_remotes_rf.js');
function card() {
  for (const n of [...body.walk()]) if (n.id && n.parentNode) n.parentNode.removeChild(n);
  const sel = document.createElement('select');
  sel.id = 'updateChannel';
  for (const v of ['stable', 'beta', 'nightly', 'dev']) {
    const o = document.createElement('option');
    o.value = v;
    sel.appendChild(o);
  }
  body.appendChild(sel);
  for (const id of ['updateDevRow', 'updateDevNotice', 'updateBuildInfo']) {
    const d = document.createElement('div');
    d.id = id;
    body.appendChild(d);
  }
  return Object.create(HarmonyAppRemotesRf.prototype);
}

await check('authentication off: the development options are disabled with the reason', () => {
  const app = card();
  app.applyChannelStatus({ channel: 'stable', channel_value: 'stable', current_version: '4.0.0', dev_channel_available: true,
    dev_channel_allowed: false, dev_channel_refusal: 'Enable authentication first', build: { dev: false } });
  const opts = document.getElementById('updateChannel').options;
  const nightly = opts.find(o => o.value === 'nightly');
  assert.equal(nightly.disabled, true);
  assert.equal(nightly.style.display, '');
  assert.equal(nightly.title, 'Enable authentication first');
  assert.equal(document.getElementById('updateDevNotice').textContent, 'Enable authentication first');
  assert.equal(app.devInvolved, false);
});

await check('no development key: the options are hidden', () => {
  const app = card();
  app.applyChannelStatus({ channel: 'stable', current_version: '4.0.0', dev_channel_available: false, dev_channel_allowed: false });
  assert.equal(document.getElementById('updateChannel').options.find(o => o.value === 'dev').style.display, 'none');
});

await check('a pull request channel: the picker row, the Hub answers, the build shown', () => {
  const app = card();
  app.applyChannelStatus({ channel: 'pr', channel_pr: 317, channel_value: 'pr:317', current_version: '4.0.0.58',
    dev_channel_available: true, dev_channel_allowed: true, dev_channel_refusal: null,
    build: { dev: true, kind: 'pr', pr: 317, version: '4.0.0.58', commit: 'abc1234' } });
  assert.equal(document.getElementById('updateChannel').value, 'dev');
  assert.equal(document.getElementById('updateDevRow').style.display, '');
  assert.equal(app.devInvolved, true);
  assert.equal(app.updateChannelValue, 'pr:317');
  assert.notEqual(document.getElementById('updateBuildInfo').style.display, 'none');
});

await check('on a development channel the browser reads no branch', async () => {
  const app = card();
  app.devInvolved = true;
  let fetched = 0;
  const old = globalThis.fetch;
  globalThis.fetch = async () => { fetched++; return new Response('4.0.1'); };
  assert.equal(await app.fetchOnlineHubVersion(), '');
  globalThis.fetch = old;
  assert.equal(fetched, 0);
});

checker.finish();
