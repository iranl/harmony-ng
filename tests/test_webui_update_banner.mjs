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
    btn.app.bannerReleaseUrl = 'https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.0.0';
    await btn.fire('click');
    await tick(5);
  } finally {
    globalThis.window.open = prevOpen;
  }
  assert.equal(calls.install, 0, 'no install');
  assert.deepEqual(opened, ['https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.0.0'], 'release page opened');
});

const { HarmonyAppHubsNetwork } = await import('../android-app/src/app/app_hubs_network.js');

await check.check('online version: beta takes the newer branch, VERSION_V4, page never from release.json', async () => {
  const app = Object.create(HarmonyAppHubsNetwork.prototype);
  const files = {};
  const prevFetch = globalThis.fetch;
  globalThis.fetch = async (url) => {
    const path = new URL(String(url)).pathname.replace('/Harmony-NG/harmony-ng/', '');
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
    assert.equal(app.bundleOnlyUrl('4.5.1', '4.6.0'), 'https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.6.0');
    assert.equal(app.bundleOnlyUrl('3.9.0', '4.5.1'), 'https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.5.1');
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
    app.bannerReleaseUrl = 'https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.0.0';
    app.client = { getUpdateStatus: async () => ({}), applyUpdate: async () => ({}) };
    await Promise.race([app.installSoftwareUpdate().catch(() => {}), tick(5)]);
  } finally {
    globalThis.window.open = prevOpen;
  }
  assert.deepEqual(opened, [], 'no release page for a mirror');
  // the official v4 branch the field shows by default is no mirror
  repo.value = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4';
  globalThis.window.open = (url) => { opened.push(url); };
  try {
    const app = Object.create(HarmonyAppHubsNetwork.prototype);
    app.bannerReleaseUrl = 'https://github.com/Harmony-NG/harmony-ng/releases/tag/v5.0.0';
    app.client = { getUpdateStatus: async () => ({}), applyUpdate: async () => ({}) };
    await Promise.race([app.installSoftwareUpdate().catch(() => {}), tick(5)]);
  } finally {
    globalThis.window.open = prevOpen;
  }
  assert.deepEqual(opened, ['https://github.com/Harmony-NG/harmony-ng/releases/tag/v5.0.0'], 'ota4: the release page');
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
  assert.equal(own.bannerReleaseUrl, 'https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.0.0');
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

await check.check('the official source is the Hub platform branch, and update.sh decides the version', async () => {
  const { setOtaSource, otaSource } = await import('../android-app/src/update_source.js');
  const app = Object.create(HarmonyAppHubsNetwork.prototype);
  const files = {};
  const reads = [];
  const prevFetch = globalThis.fetch;
  globalThis.fetch = async (url) => {
    const path = new URL(String(url)).pathname.replace('/Harmony-NG/harmony-ng/', '');
    reads.push(path);
    return path in files ? new Response(files[path], { status: 200 }) : new Response('', { status: 404 });
  };
  try {
    // a v4-time64 Hub (update_repo_default ota4-time64): the v4 branch keeps an older release
    files['ota4/VERSION'] = '4.0.2\n';
    files['ota-beta/VERSION'] = '4.0.3\n';
    files['ota4-time64/VERSION'] = '4.2.0\n';
    files['ota-beta-time64/VERSION'] = '4.3.0\n';
    setOtaSource('', 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4-time64/');
    assert.equal(otaSource(), 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4-time64');
    app.updateChannel = 'stable';
    assert.equal(await app.fetchOnlineHubVersion(), '4.2.0', 'time64 stable branch');
    app.updateChannel = 'beta';
    assert.equal(await app.fetchOnlineHubVersion(), '4.3.0', 'time64 beta branch');
    assert.ok(!reads.some((r) => r === 'ota4/VERSION' || r === 'ota-beta/VERSION'), `never a v4 branch: ${reads}`);
    assert.equal(app.explicitRepo('https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4-time64'), '', 'official: no repo');
    assert.equal(app.explicitRepo('https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4'), '', 'either platform: no repo');

    // a v4 Hub: ota4 again (the default is the Hub's, not kept from the last Hub)
    setOtaSource('', 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4');
    app.updateChannel = 'stable';
    assert.equal(await app.fetchOnlineHubVersion(), '4.0.2');

    // Check: the official source sends no version (update.sh picks the branch and follows
    // VERSION_TIME64), and the Hub's answer, the crossing, is shown
    for (const n of [...body.walk()]) if (n.id && n.parentNode) n.parentNode.removeChild(n);
    for (const id of ['updateLog', 'updateRepo', 'updateToken']) {
      const el = document.createElement(id === 'updateLog' ? 'div' : 'input');
      el.id = id;
      el.value = '';
      body.appendChild(el);
    }
    const sent = [];
    const status = { current_version: '4.0.2', remote_version: '4.2.0', update_available: true };
    const own = Object.create(HarmonyAppHubsNetwork.prototype);
    own.updateChannel = 'stable';
    own.devInvolved = false;
    own.client = {
      checkUpdate: async (force, repo, token, ver) => { sent.push({ repo, ver }); return { remote_version: '4.2.0' }; },
      getUpdateStatus: async () => status, saveSettings: async () => ({}), getSettings: async () => ({}),
    };
    const papp = new Proxy(own, { get: (t, k) => (k in t ? t[k] : () => {}) });
    document.getElementById('updateRepo').value = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4';
    await own.checkSoftwareUpdate.call(papp);
    assert.deepEqual(sent.pop(), { repo: '', ver: '' }, 'official: no repo, no version');
    assert.match(document.getElementById('updateLog').textContent, /4\.2\.0/, 'the crossing is offered');
    assert.doesNotMatch(document.getElementById('updateLog').textContent, /up to date/i);
    // a mirror: the browser's version goes along (the Hub stores it)
    files['mirror/VERSION'] = '4.1.0\n';
    document.getElementById('updateRepo').value = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/mirror';
    await own.checkSoftwareUpdate.call(papp);
    assert.deepEqual(sent.pop(), { repo: 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/mirror', ver: '4.1.0' });
    setOtaSource('', 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4');

    // the banner: an update the Hub found itself (the crossing) beats the older branch version
    for (const n of [...body.walk()]) if (n.id && n.parentNode) n.parentNode.removeChild(n);
    for (const id of ['hubUpdateBanner', 'hubUpdateTitle', 'hubUpdateDesc', 'btnHubUpdateBanner', 'btnHubUpdateDismiss']) {
      const el = document.createElement(id.startsWith('btn') ? 'button' : 'div');
      el.id = id;
      el.style.display = 'none';
      body.appendChild(el);
    }
    const b = Object.create(HarmonyAppHubsNetwork.prototype);
    Object.assign(b, { onlineVersion: '4.0.2', onlineNextMajor: '', isUpdating: false, pollTimerActive: false, updateChannel: 'stable' });
    b.client = { getUpdateStatus: async () => status, getRfStatus: async () => null };
    const bapp = new Proxy(b, { get: (t, k) => (k in t ? t[k] : () => {}) });
    await b.checkBanners.call(bapp);
    assert.equal(document.getElementById('hubUpdateBanner').style.display, 'flex', 'crossing shown');
    assert.match(document.getElementById('hubUpdateDesc').textContent + document.getElementById('hubUpdateTitle').textContent, /4\.2\.0/);
    // a mirror: the browser's read stays the answer (the banner is worked out for the official branch)
    setOtaSource('https://mirror.example/hng');
    document.getElementById('hubUpdateBanner').style.display = 'none';
    status.remote_version = '4.0.2';
    status.update_available = false;
    await b.checkBanners.call(bapp);
    assert.equal(document.getElementById('hubUpdateBanner').style.display, 'none', 'nothing newer: no banner');
    setOtaSource('');
  } finally {
    globalThis.fetch = prevFetch;
  }
});

// Review of 73c2f2d1, point 3: the places that read the Hub's settings pass its platform branch
// (update_repo_default), a Hub without one (v3) resets it, and the version and banner rules
await check.check('the settings readers set the Hub platform branch, and a Hub without one resets it', async () => {
  const { setOtaSource, otaSource } = await import('../android-app/src/update_source.js');
  const { HarmonyAppSettingsSystem } = await import('../android-app/src/app/app_settings_system.js');
  const T64 = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4-time64';
  const V4 = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4';
  const files = { 'ota4/VERSION': '4.0.2\n', 'ota4-time64/VERSION': '4.2.0\n' };
  const prevFetch = globalThis.fetch;
  globalThis.fetch = async (url) => {
    const path = new URL(String(url)).pathname.replace('/Harmony-NG/harmony-ng/', '');
    return path in files ? new Response(files[path], { status: 200 }) : new Response('', { status: 404 });
  };
  try {
    // the banner's version check (checkOnlineVersions): a v4-time64 Hub, then a v3 Hub
    let settings = { update_repo: '', update_repo_default: T64 };
    const own = Object.create(HarmonyAppHubsNetwork.prototype);
    own.updateChannel = 'stable';
    own.devInvolved = false;   // (the stand-in answers a function for any other property)
    own.client = { getSettings: async () => settings, getUpdateStatus: async () => ({}) };
    const app = new Proxy(own, { get: (t, k) => (k in t ? t[k] : () => {}) });
    setOtaSource('', V4);
    await own.checkOnlineVersions.call(app);
    assert.equal(otaSource(), T64, 'checkOnlineVersions: the Hub platform branch');
    assert.equal(own.onlineVersion, '4.2.0', 'read from ota4-time64');
    settings = { update_repo: '' };
    await own.checkOnlineVersions.call(app);
    assert.equal(otaSource(), V4, 'a Hub without update_repo_default: ota4, not the last Hub branch');
    assert.equal(own.onlineVersion, '4.0.2');

    // the System page (loadSystemView): the same, and the source field shows it
    for (const n of [...body.walk()]) if (n.id && n.parentNode) n.parentNode.removeChild(n);
    const repo = document.createElement('input');
    repo.id = 'updateRepo';
    body.appendChild(repo);
    const sys = Object.create(HarmonyAppSettingsSystem.prototype);
    const client = new Proxy({ getSettings: async () => settings }, { get: (t, k) => (k in t ? t[k] : async () => null) });
    sys.client = client;
    const sapp = new Proxy(sys, { get: (t, k) => (k in t ? t[k] : () => {}) });
    settings = { update_repo: '', update_repo_default: T64 };
    setOtaSource('', V4);
    await sys.loadSystemView.call(sapp).catch(() => {});
    await tick(5);
    assert.equal(otaSource(), T64, 'System page: the Hub platform branch');
    assert.equal(repo.value, T64, 'the field shows it');
    settings = { update_repo: '' };
    await sys.loadSystemView.call(sapp).catch(() => {});
    await tick(5);
    assert.equal(otaSource(), V4, 'System page: a Hub without update_repo_default resets it');
  } finally {
    globalThis.fetch = prevFetch;
    setOtaSource('', 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4');
  }
});

await check.check('Check: a failed check on the Hub does not hide the version the browser read', async () => {
  const { setOtaSource } = await import('../android-app/src/update_source.js');
  const prevFetch = globalThis.fetch;
  globalThis.fetch = async (url) => {
    const path = new URL(String(url)).pathname.replace('/Harmony-NG/harmony-ng/', '');
    return path === 'ota4/VERSION' ? new Response('4.1.0\n', { status: 200 }) : new Response('', { status: 404 });
  };
  try {
    setOtaSource('', 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4');
    for (const n of [...body.walk()]) if (n.id && n.parentNode) n.parentNode.removeChild(n);
    for (const id of ['updateLog', 'updateRepo', 'updateToken']) {
      const el = document.createElement(id === 'updateLog' ? 'div' : 'input');
      el.id = id;
      el.value = '';
      body.appendChild(el);
    }
    const own = Object.create(HarmonyAppHubsNetwork.prototype);
    own.updateChannel = 'stable';
    own.devInvolved = false;
    // the Hub could not reach the source: its answer is the installed version
    own.client = {
      checkUpdate: async () => ({ remote_version: '4.0.2' }),
      getUpdateStatus: async () => ({ current_version: '4.0.2', remote_version: '4.0.2', update_available: false }),
      saveSettings: async () => ({}), getSettings: async () => ({}),
    };
    const papp = new Proxy(own, { get: (t, k) => (k in t ? t[k] : () => {}) });
    await own.checkSoftwareUpdate.call(papp);
    const text = document.getElementById('updateLog').textContent;
    assert.match(text, /4\.1\.0/, 'the browser read 4.1.0');
    assert.doesNotMatch(text, /up to date/i);
  } finally {
    globalThis.fetch = prevFetch;
  }
});

await check.check('banner: a mirror takes the version the browser read, not the Hub one', async () => {
  const { setOtaSource } = await import('../android-app/src/update_source.js');
  for (const n of [...body.walk()]) if (n.id && n.parentNode) n.parentNode.removeChild(n);
  for (const id of ['hubUpdateBanner', 'hubUpdateTitle', 'hubUpdateDesc', 'btnHubUpdateBanner', 'btnHubUpdateDismiss']) {
    const el = document.createElement(id.startsWith('btn') ? 'button' : 'div');
    el.id = id;
    el.style.display = 'none';
    body.appendChild(el);
  }
  const b = Object.create(HarmonyAppHubsNetwork.prototype);
  Object.assign(b, { onlineVersion: '4.0.2', onlineNextMajor: '', isUpdating: false, pollTimerActive: false, updateChannel: 'stable',
    devInvolved: false });
  // the Hub knows a newer version (from the official branch, before the mirror was set)
  b.client = { getUpdateStatus: async () => ({ current_version: '4.0.2', remote_version: '4.2.0', update_available: true }),
    getRfStatus: async () => null };
  const bapp = new Proxy(b, { get: (t, k) => (k in t ? t[k] : () => {}) });
  try {
    setOtaSource('https://mirror.example/hng');
    await b.checkBanners.call(bapp);
    assert.equal(document.getElementById('hubUpdateBanner').style.display, 'none', 'the mirror holds 4.0.2: no banner');
    setOtaSource('', 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4');
    await b.checkBanners.call(bapp);
    assert.equal(document.getElementById('hubUpdateBanner').style.display, 'flex', 'official: the Hub found 4.2.0');
  } finally {
    setOtaSource('', 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4');
  }
});

await check.check('a release for the bundle only: the time64 branches count as official', async () => {
  for (const branch of ['ota4-time64', 'ota-beta-time64']) {
    setup();
    const repo = document.createElement('input');
    repo.id = 'updateRepo';
    repo.value = `https://raw.githubusercontent.com/Harmony-NG/harmony-ng/${branch}`;
    body.appendChild(repo);
    const opened = [];
    const prevOpen = globalThis.window.open;
    globalThis.window.open = (url) => { opened.push(url); };
    try {
      const app = Object.create(HarmonyAppHubsNetwork.prototype);
      app.bannerReleaseUrl = 'https://github.com/Harmony-NG/harmony-ng/releases/tag/v5.0.0';
      app.client = { getUpdateStatus: async () => ({}), applyUpdate: async () => ({}) };
      await Promise.race([app.installSoftwareUpdate().catch(() => {}), tick(5)]);
    } finally {
      globalThis.window.open = prevOpen;
    }
    assert.deepEqual(opened, ['https://github.com/Harmony-NG/harmony-ng/releases/tag/v5.0.0'], `${branch}: the release page`);
  }
});

await check.check('new UI: the System view sets the Hub platform branch, and a Hub without one resets it', async () => {
  const { api } = await import('../frontend/src/api/index.js');
  const { createView } = await import('../frontend/src/views/setup/system.js');
  const { setOtaSource, officialSource } = await import('../frontend/src/utils/update_source.js');
  const T64 = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4-time64';
  const V4 = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4';
  const prev = api.getSettings;
  try {
    setOtaSource('', V4);
    api.getSettings = async () => ({ update_repo: '', update_repo_default: T64 });
    createView();
    await tick(10);
    assert.equal(officialSource(), T64, 'a v4-time64 Hub: its branch');
    api.getSettings = async () => ({ update_repo: '' });
    createView();
    await tick(10);
    assert.equal(officialSource(), V4, 'a Hub without update_repo_default: ota4, not the last Hub branch');
  } finally {
    api.getSettings = prev;
    setOtaSource('', V4);
  }
});

check.finish();
