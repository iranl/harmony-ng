// The "Update Hub" button of the legacy web UI's update banner must start the update, as
// Install Update on the System page does, and not only open that page.
// Runs in Node with a stand-in DOM and a stubbed Hub: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, tick, allowJsonImports } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
globalThis.location.hash = '';

const posts = [];
globalThis.fetch = async (url, opts = {}) => {
  const path = new URL(String(url), 'http://192.168.1.20/').pathname;
  if ((opts.method || 'GET') === 'POST') posts.push({ path, body: new URLSearchParams(opts.body) });
  return new Response('{}', { status: 200, headers: { 'Content-Type': 'application/json' } });
};

const check = makeChecker('Web UI update banner button');
const { HarmonyAppEventsActions } = await import('../android-app/src/app/app_events_actions.js');

function setup() {
  for (const n of [...body.walk()]) if (n.id && n.parentNode) n.parentNode.removeChild(n);
  const btn = document.createElement('button');
  btn.id = 'btnHubUpdateBanner';
  body.appendChild(btn);
  const form = document.createElement('form');
  form.id = 'updateForm';
  let scrolled = 0;
  form.scrollIntoView = () => { scrolled++; };
  body.appendChild(form);
  const calls = { install: 0, tabs: [] };
  const own = Object.create(HarmonyAppEventsActions.prototype);
  own.installSoftwareUpdate = async () => { calls.install++; };
  own.bannerReleaseUrl = '';
  own.switchTab = (tab) => { calls.tabs.push(tab); };
  // The binder also sets up other panels through helpers of other mixins: those are no-ops here.
  const app = new Proxy(own, { get: (t, k) => (k in t ? t[k] : () => {}) });
  own.bindIrAndSettingsEvents.call(app);
  btn.app = own;
  return { btn, calls, scrolled: () => scrolled };
}

await check.check('banner button starts the install', async () => {
  const { btn, calls, scrolled } = setup();
  await btn.fire('click');
  await tick(5);
  assert.equal(calls.install, 1, 'installSoftwareUpdate called once');
  assert.deepEqual(calls.tabs, [], 'no tab switch');
  assert.equal(scrolled(), 0, 'no scroll to the update card');
});

await check.check('a release for the bundle only opens its page instead', async () => {
  const { btn, calls } = setup();
  const opened = [];
  const prevOpen = globalThis.window.open;
  globalThis.window.open = (url) => { opened.push(url); };
  try {
    btn.app.bannerReleaseUrl = 'https://github.com/iranl/harmony-ng/releases/tag/v4.0.0';
    await btn.fire('click');
    await tick(5);
  } finally {
    globalThis.window.open = prevOpen;
  }
  assert.equal(calls.install, 0, 'no install');
  assert.deepEqual(opened, ['https://github.com/iranl/harmony-ng/releases/tag/v4.0.0'], 'release page opened');
});

const { HarmonyAppHubsNetwork } = await import('../android-app/src/app/app_hubs_network.js');

await check.check('online version: beta takes the newer branch, VERSION_V4, page never from release.json', async () => {
  const app = Object.create(HarmonyAppHubsNetwork.prototype);
  const files = {};
  const prevFetch = globalThis.fetch;
  globalThis.fetch = async (url) => {
    const path = new URL(String(url)).pathname.replace('/iranl/harmony-ng/', '');
    return path in files ? new Response(files[path], { status: 200 }) : new Response('', { status: 404 });
  };
  try {
    // the Linux 6.18 (v4) tree: stable is ota4, a v4 branch has only the plain VERSION
    files['ota4/VERSION'] = '4.5.1\n';
    files['ota/v2/VERSION'] = '3.9.0\n';
    files['ota/VERSION_V4'] = '4.5.1\n';
    app.updateChannel = 'beta';
    // no ota-beta branch: the stable release
    assert.equal(await app.fetchOnlineHubVersion(), '4.5.1');
    assert.equal(app.onlineNextMajor, '4.5.1');
    files['ota-beta/VERSION'] = '4.5.0\n';
    assert.equal(await app.fetchOnlineHubVersion(), '4.5.1', 'a full release newer than the pre-release');
    files['ota-beta/VERSION'] = '4.6.0\n';
    files['ota-beta/release.json'] = JSON.stringify({ version: '4.6.0', ota_installable: false, release_url: 'https://example.org/x.zip' });
    assert.equal(await app.fetchOnlineHubVersion(), '4.6.0');
    assert.equal(app.bundleOnlyUrl('4.5.1', '4.6.0'), 'https://github.com/iranl/harmony-ng/releases/tag/v4.6.0');
    assert.equal(app.bundleOnlyUrl('3.9.0', '4.5.1'), 'https://github.com/iranl/harmony-ng/releases/tag/v4.5.1');
    files['ota-beta/VERSION'] = '5.0.0\n';
    assert.equal(await app.fetchOnlineHubVersion(), '4.5.1', 'a pre-release of another major version is not followed');
    // before the first v4 full release (no ota4): a v4 pre-release is followed on beta, a v3 one
    // (1.14.0 in its plain VERSION) is not
    delete files['ota4/VERSION'];
    files['ota-beta/VERSION'] = '1.14.0\n';
    assert.equal(await app.fetchOnlineHubVersion(), '', 'no v4 release yet: nothing');
    files['ota-beta/VERSION'] = '4.0.0\n';
    assert.equal(await app.fetchOnlineHubVersion(), '4.0.0');
    files['ota4/VERSION'] = '4.5.1\n';
    app.updateChannel = 'stable';
    assert.equal(await app.fetchOnlineHubVersion(), '4.5.1');
    assert.equal(app.bundleOnlyUrl('4.5.0', '4.5.1'), '', 'same major, no notice: installs online');
  } finally {
    globalThis.fetch = prevFetch;
  }
});

await check.check('a mirror installs instead of opening the release page', async () => {
  setup();
  const repo = document.createElement('input');
  repo.id = 'updateRepo';
  repo.value = 'https://mirror.example/hng';
  body.appendChild(repo);
  const opened = [];
  const prevOpen = globalThis.window.open;
  globalThis.window.open = (url) => { opened.push(url); };
  try {
    const app = Object.create(HarmonyAppHubsNetwork.prototype);
    app.bannerReleaseUrl = 'https://github.com/iranl/harmony-ng/releases/tag/v4.0.0';
    app.client = { getUpdateStatus: async () => ({}), applyUpdate: async () => ({}) };
    await Promise.race([app.installSoftwareUpdate().catch(() => {}), tick(5)]);
  } finally {
    globalThis.window.open = prevOpen;
  }
  assert.deepEqual(opened, [], 'no release page for a mirror');
  // the official v4 branch the field shows by default is no mirror
  repo.value = 'https://raw.githubusercontent.com/iranl/harmony-ng/ota4';
  globalThis.window.open = (url) => { opened.push(url); };
  try {
    const app = Object.create(HarmonyAppHubsNetwork.prototype);
    app.bannerReleaseUrl = 'https://github.com/iranl/harmony-ng/releases/tag/v5.0.0';
    app.client = { getUpdateStatus: async () => ({}), applyUpdate: async () => ({}) };
    await Promise.race([app.installSoftwareUpdate().catch(() => {}), tick(5)]);
  } finally {
    globalThis.window.open = prevOpen;
  }
  assert.deepEqual(opened, ['https://github.com/iranl/harmony-ng/releases/tag/v5.0.0'], 'ota4: the release page');
});

await check.check('the next major version: banner once per version, dismissable, no beta select on v3', async () => {
  for (const n of [...body.walk()]) if (n.id && n.parentNode) n.parentNode.removeChild(n);
  for (const id of ['hubUpdateBanner', 'hubUpdateTitle', 'hubUpdateDesc', 'btnHubUpdateBanner', 'btnHubUpdateDismiss',
    'updateChannelRow']) {
    const el = document.createElement(id.startsWith('btn') ? 'button' : 'div');
    el.id = id;
    el.style.display = 'none';
    body.appendChild(el);
  }
  const own = Object.create(HarmonyAppHubsNetwork.prototype);
  own.onlineVersion = '3.5.0';
  own.onlineNextMajor = '';
  own.isUpdating = false;
  own.pollTimerActive = false;
  own.updateChannel = 'stable';
  own.client = {
    getUpdateStatus: async () => ({ current_version: '3.5.0', next_major_version: '4.0.0', channel: 'stable' }),
    getRfStatus: async () => null,
  };
  const app = new Proxy(own, { get: (t, k) => (k in t ? t[k] : () => {}) });
  try { localStorage.removeItem('hng_next_major_dismissed'); } catch (_) { }
  await own.checkBanners.call(app);
  const banner = document.getElementById('hubUpdateBanner');
  assert.equal(banner.style.display, 'flex', 'v4 shown on an up-to-date v3 Hub');
  assert.equal(own.bannerReleaseUrl, 'https://github.com/iranl/harmony-ng/releases/tag/v4.0.0');
  assert.equal(document.getElementById('btnHubUpdateDismiss').style.display, '', 'dismiss offered');
  assert.equal(document.getElementById('updateChannelRow').style.display, 'none', 'no beta select on v3');
  own.bindIrAndSettingsEvents.call(app);
  await document.getElementById('btnHubUpdateDismiss').fire('click');
  assert.equal(banner.style.display, 'none', 'dismissed');
  await own.checkBanners.call(app);
  assert.equal(banner.style.display, 'none', 'stays dismissed for 4.0.0');
  own.client.getUpdateStatus = async () => ({ current_version: '3.5.0', next_major_version: '4.1.0' });
  await own.checkBanners.call(app);
  assert.equal(banner.style.display, 'flex', 'a newer next major version shows again');
  // a Hub on that major version already: VERSION_V4 is no "next major version" for it
  try { localStorage.removeItem('hng_next_major_dismissed'); } catch (_) { }
  banner.style.display = 'none';
  own.onlineVersion = '4.0.0';
  own.client.getUpdateStatus = async () => ({ current_version: '4.0.0', next_major_version: '4.1.0' });
  await own.checkBanners.call(app);
  assert.equal(banner.style.display, 'none', 'no banner for 4.1.0 on a 4.0.0 Hub');
  assert.equal(document.getElementById('btnHubUpdateDismiss').style.display, 'none', 'no dismiss button');
});

await check.check('a failed kernel step: banner for the same version, and the card says so', async () => {
  for (const n of [...body.walk()]) if (n.id && n.parentNode) n.parentNode.removeChild(n);
  for (const id of ['hubUpdateBanner', 'hubUpdateTitle', 'hubUpdateDesc', 'btnHubUpdateBanner', 'btnHubUpdateDismiss',
    'updateLog']) {
    const el = document.createElement(id.startsWith('btn') ? 'button' : 'div');
    el.id = id;
    el.style.display = 'none';
    body.appendChild(el);
  }
  const own = Object.create(HarmonyAppHubsNetwork.prototype);
  own.onlineVersion = '4.0.0';
  own.onlineNextMajor = '';
  own.isUpdating = false;
  own.pollTimerActive = false;
  own.updateChannel = 'stable';
  let status = { current_version: '4.0.0', remote_version: '4.0.0', update_available: true, kernel_incomplete: true };
  own.client = { getUpdateStatus: async () => status, getRfStatus: async () => null, getSystemInfo: async () => ({}) };
  own.fetchOnlineHubVersion = async () => '4.0.0';
  const app = new Proxy(own, { get: (t, k) => (k in t ? t[k] : () => {}) });
  const banner = document.getElementById('hubUpdateBanner');
  await own.checkBanners.call(app);
  assert.equal(banner.style.display, 'flex', 'incomplete kernel: banner although the versions are equal');
  assert.equal(own.bannerReleaseUrl, '', 'installs, no release page');
  assert.match(document.getElementById('hubUpdateDesc').textContent, /restart/i);
  // the kernel was not written (retry mark): update_available with the installed version
  status = { current_version: '4.0.0', remote_version: '4.0.0', update_available: true, kernel_incomplete: false };
  banner.style.display = 'none';
  await own.checkBanners.call(app);
  assert.equal(banner.style.display, 'flex', 'retry: banner');
  assert.match(document.getElementById('hubUpdateDesc').textContent, /not written/);
  await own.showSoftwareVersions.call(app);
  assert.match(document.getElementById('updateLog').textContent, /not written/, 'the card status line');
  own.client.checkUpdate = async () => ({ remote_version: '4.0.0' });
  own.client.saveSettings = async () => ({});
  own.client.getSettings = async () => ({});
  document.getElementById('updateLog').textContent = '';
  await own.checkSoftwareUpdate.call(app);
  assert.match(document.getElementById('updateLog').textContent, /not written/, 'Check for Updates says it too');
  // up to date: no banner
  status = { current_version: '4.0.0', remote_version: '4.0.0', update_available: false, kernel_incomplete: false };
  banner.style.display = 'none';
  await own.checkBanners.call(app);
  assert.equal(banner.style.display, 'none', 'up to date: no banner');
});

check.finish();
