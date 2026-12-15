// Shared plugin library and update rules. No Hub or network.
import assert from 'node:assert/strict';
import { installRelease } from '../web-shared/plugin_update.mjs';
import { installFakeDom, makeChecker, allowJsonImports } from './webui_fake_dom.mjs';
import {
  capacity, checkMemory, libraryFilter, matchesPlugin, memoryOf, pluginFacts, pluginInfo,
  presentCard, sameConnection, showBytes, summary,
} from '../web-shared/plugin_library.mjs';

import { device, make, release, remote } from './plugin_fixture.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const t = makeChecker('Hub plugin library');
const tr = key => ({ plg_lib_free: '{size} free', plg_storage_used: '{pct}% used', unknown: 'Unknown' }[key] || key);
const status = { role: 'admin', auth_enabled: true, hub_id: 'fixture-a', hub_name: 'Office' };
const readout = { mem_total_kb: 30720, mem_available_kb: 5120 };

await t.check('roles come from declarations or definitions, never the ID or artwork', () => {
  assert.equal(pluginInfo(device).kind, 'device');
  assert.equal(pluginInfo(remote).kind, 'remote');
  assert.equal(pluginInfo({ id: 'ps3-bd-remote' }).kind, '');
  for (const entry of [{ ...device, kind: 'remote' }, { ...remote, kind: 'device' },
    { ...device, kind: 'bridge' }, { ...device, plugin_api: 2 }, { ...device, remote_definition: {} },
    { ...device, manifest: { plugin_api: 99 }, plugin_api: 1 }, { device_definition: [] }]) {
    assert.equal(pluginInfo(entry).kind, '');
  }
  assert(matchesPlugin(pluginInfo(device), 'device', ' SCREEN cinema '));
  assert(!matchesPlugin(pluginInfo(device), 'remote', 'cinéma'));
  assert(matchesPlugin(pluginInfo({ id: 'a_b-c' }), '', 'A-B C'));
});

await t.check('numeric readings reject malformed, unavailable and contradictory values', () => {
  for (const n of [undefined, NaN, -1, false, '12', null, 0.1, 2 ** 55]) {
    assert.equal(capacity(1024, n), null);
    assert.equal(showBytes(n), '');
    assert.equal(memoryOf({ mem_total_kb: 30720, mem_available_kb: n }), null);
  }
  assert.equal(capacity(0, 0), null);
  assert.equal(capacity(1, 2), null);
  assert.equal(capacity(5, 0).used, 5);
  assert.equal(memoryOf({ ...readout, ok: false }), null);
  assert.equal(memoryOf({ ...readout, mem_total_kb: 2 ** 48 }), null);
  assert.equal(showBytes(0), '0 B');
  assert.equal(showBytes(2048), '2 KiB');
  assert.equal(showBytes(1048576), '1 MiB');
});

await t.check('details distinguish size, command count, remote buttons and process RSS', () => {
  const facts = p => Object.fromEntries(pluginFacts(p, true));
  assert.deepEqual(facts(device), { installed_size: '2 KiB', commands: 1, rss: '' });
  assert.equal(facts({ ...device, pid: 73, rss_kb: 4096 }).rss, '4 MiB');
  assert.equal(facts({ ...device, rss_kb: 4096 }).rss, '');
  assert.equal(facts({ ...device, pid: 73, running: false, rss_kb: 3 }).rss, undefined);
  assert.deepEqual(facts({ ...remote, running: true, rss_kb: 4096, pid: 73 }), { buttons: 2, installed_size: '' });
  // A Hub can replace a catalog digest without updating the associated size.
  assert.deepEqual(pluginFacts({ id: 'x', version: '1.1', sha256: 'f'.repeat(64), download_bytes: 1 }, false), []);
});

await t.check('roles and Hub identity gate the optional memory check', async () => {
  let systemReads = 0;
  const client = { getSystemInfo: async () => { systemReads++; return readout; } };
  for (const overrides of [{ role: 'user' }, { auth_enabled: false }, { hub_id: 'unknown' }, { hub_id: '' }, { ok: false }]) {
    client.getStatus = async () => ({ ...status, ...overrides });
    assert.equal(await checkMemory(client, () => true), null);
  }
  assert.equal(systemReads, 0);
  client.getStatus = async () => ({ ...status, ...readout });
  assert.equal((await checkMemory(client, () => true)).ram, '32 MB RAM');
  assert.equal(systemReads, 0);
  client.getStatus = async () => status;
  const info = await checkMemory(client, () => true);
  assert.equal(info.memory.available, 5120 * 1024);
  assert.equal(systemReads, 1);
  for (const conflict of [{ hub_id: 'fixture-b' }, { hub_name: 'Garden' }, { ok: false }]) {
    client.getSystemInfo = async () => ({ ...readout, ...conflict });
    assert.equal(await checkMemory(client, () => true), null);
  }
  client.getStatus = async () => ({ ...status, mem_total_kb: 61440 });
  client.getSystemInfo = async () => readout;
  assert.equal(await checkMemory(client, () => true), null);
});

await t.check('late responses do not cross a changed Hub, URL or session', async () => {
  for (const swap of [{ hub: {} }, { sessionVersion: 2 }, { baseUrl: 'fixture-b' }]) {
    const client = { getStatus: async () => status,
      getSystemInfo: async () => { Object.assign(client, swap); return readout; } };
    assert.equal(await checkMemory(client, sameConnection(client)), null);
  }
  let reads = 0;
  const client = { getStatus: async () => { client.hub = {}; return status; },
    getSystemInfo: async () => { reads++; return readout; } };
  assert.equal(await checkMemory(client, sameConnection(client)), null);
  assert.equal(reads, 0);
});

await t.check('capacity appears on demand, unknown is distinct from zero and low space is visible', async () => {
  const banner = make('pl-capacity');
  body.appendChild(banner);
  let reads = 0;
  const client = { getStatus: async () => { reads++; return status; },
    getSystemInfo: async () => ({ ...readout, mem_total_kb: 61440 }) };
  summary(banner, { storage: { total_bytes: 4096, free_bytes: 0 } }, 'Office', tr, client, () => true);
  assert.match(banner.querySelector('.pl-low').textContent, /100% used.*0 B free/);
  assert.equal(reads, 0);
  await banner.querySelector('button').click();
  assert.equal(reads, 1);
  assert.match(banner.textContent, /64 MB RAM/);
  assert.equal(banner.querySelectorAll('progress').length, 2);
  assert.match(banner.querySelector('.pl-ram progress').getAttribute('aria-valuetext'), /5 MiB free/);
  summary(banner, null, '', tr);
  assert.equal(banner.querySelector('progress'), null);
  assert.match(banner.textContent, /Unknown/);
  banner.remove();
});

await t.check('art is fixed locally and the disclosure keeps the original actions', async () => {
  const card = make('pl-card');
  const btn = make('pl-primary', 'button'), extra = make('pl-extra');
  card.append(btn, extra);
  const text = '<b>Studio</b>';
  presentCard(card, { ...remote, id: '../images/widget', name: text, description: text }, true, tr);
  assert(card.querySelector('.pl-package'));
  assert.equal(card.querySelector('h3').textContent, text);
  assert.equal(card.querySelector('b'), null);
  assert.equal(card.querySelector('img'), null);
  assert.equal(card.querySelector('.pl-actions .pl-primary'), btn);
  assert.equal(card.querySelector('.pl-facts .pl-extra'), extra);
  const toggle = card.querySelector('.pl-more');
  assert.equal(toggle.getAttribute('aria-expanded'), 'false');
  await toggle.click();
  assert.equal(toggle.getAttribute('aria-expanded'), 'true');
  assert.equal(card.querySelector('.pl-facts').hidden, false);
  assert.equal(card.querySelectorAll('.pl-chips li').length, 2);
  assert.equal(card.querySelector('.pl-chips li').textContent, 'Cue');
  assert.equal(card.querySelector('.pl-chips li').title, 'Play');
  await toggle.click();
  assert.equal(card.querySelector('.pl-facts').hidden, true);
});

await t.check('filter and layout changes preserve controls and clear on Hub switch', async () => {
  const scope = make('pl-library'), controls = make(''), grid = make('pl-grid');
  scope.append(controls, grid);
  const rows = [device, remote, { id: 'watch', kind: 'future' }];
  const cards = rows.map(p => {
    const card = make('pl-card');
    grid.appendChild(card);
    presentCard(card, p, true, tr);
    return card;
  });
  const load = libraryFilter(controls, tr);
  load(grid, rows);
  const search = controls.querySelector('input');
  assert(search.getAttribute('aria-label'));
  await controls.querySelectorAll('.pl-filter')[2].click();
  assert.deepEqual(cards.map(c => c.hidden), [true, false, true]);
  search.value = 'zzz';
  await search.fire('input');
  assert.equal(controls.querySelector('.pl-none').hidden, false);
  await controls.querySelector('.pl-none button').click();
  assert(cards.every(c => !c.hidden));
  await controls.querySelector('.pl-list-icon').click();
  assert(scope.classList.contains('pl-compact'));
  search.value = 'dusk';
  await search.fire('input');
  load(null);
  load(grid, rows);
  assert.equal(search.value, 'dusk');
  assert.deepEqual(cards.map(c => c.hidden), [false, true, true]);
  await search.fire('keydown', { key: 'Escape' });
  assert.equal(search.value, '');
  search.value = 'screen';
  load(null, [], true);
  assert.equal(search.value, '');
  assert(controls.hidden);
});

await t.check('opening a profile preserves the plugin controls without firing an action', async () => {
  const card = make('pl-card'), extra = make('pl-extra');
  const restart = make('btn-plugin-restart', 'button');
  const remove = make('btn-plugin-uninstall', 'button');
  const developer = make('btn-plugin-pull-dev', 'button');
  let actions = 0;
  for (const control of [restart, remove, developer]) {
    control.addEventListener('click', () => { actions++; });
    extra.appendChild(control);
  }
  card.appendChild(extra);
  presentCard(card, device, true, tr);
  const toggle = card.querySelector('.pl-more');
  for (let i = 0; i < 3; i++) {
    await toggle.click();
    assert.equal(card.querySelector('.pl-advanced .btn-plugin-uninstall'), remove);
    assert.equal(card.querySelector('.pl-advanced .btn-plugin-pull-dev'), developer);
    assert.equal(card.querySelector('.pl-manage .btn-plugin-restart'), restart);
    assert.equal(card.querySelectorAll('.pl-advanced').length, 1);
    await card.fire('keydown', { key: 'Escape' });
    assert(card.querySelector('.pl-facts').hidden);
  }
  assert.equal(actions, 0);
});

const installOptions = {
  current: () => true, t: tr, refresh: async () => [release],
  fallback: () => assert.fail('the update was retried'),
};
const failed = status => Object.assign(new Error('refused'), { status });

await t.check('the Hub must confirm the exact installed version before success', async () => {
  const client = { installPlugin: async () => ({ ok: true }) };
  assert.equal(await installRelease(client, release, installOptions), false);
  for (const rows of [undefined, [], [release, release], [{ ...release, version: '1' }],
    [{ ...release, update_pending: true }], [{ ...release, compatible: false }]]) {
    await assert.rejects(installRelease(client, release, { ...installOptions, refresh: async () => rows }), /unconfirmed/);
  }
  await assert.rejects(installRelease({ installPlugin: async () => ({ ok: true, success: false }) },
    release, installOptions), /unconfirmed/);
  await assert.rejects(installRelease({ installPlugin: () => assert.fail('unversioned post') },
    { ...release, version: '' }, installOptions), /unconfirmed/);
  for (const ok of [null, 1, 'true', false]) {
    await assert.rejects(installRelease({ installPlugin: async () => ({ ok }) }, release, installOptions), /unconfirmed/);
  }
});

await t.check('an update must preserve explicit running, stop and disable choices', async () => {
  let posts = 0;
  const client = { installPlugin: async () => { posts++; return { ok: true }; } };
  const active = { running: true, enabled: true };
  for (const state of [active, { enabled: false, running: false }, { enabled: true, stopped: true, running: false }]) {
    const old = { ...release, version: '1', ...state };
    const options = { ...installOptions, previous: [old], refresh: async () => [{ ...release, ...state }] };
    await installRelease(client, release, options);
    await assert.rejects(installRelease(client, release, {
      ...options, refresh: async () => [{ ...release, ...(state.running ? { running: false } : active) }],
    }), /unconfirmed/);
    for (const previous of [[old, old], [{ ...old, update_pending: true }]]) {
      const n = posts;
      await assert.rejects(installRelease(client, release, { ...options, previous }), /unconfirmed/);
      assert.equal(posts, n);
    }
  }
});

await t.check('no automatic retries on a refusal, timeout or failed readback', async () => {
  for (const status of [400, 403, 409, 408, 507, undefined]) {
    let posts = 0;
    const client = { installPlugin: async () => { posts++; throw failed(status); } };
    await assert.rejects(installRelease(client, release, installOptions), /refused/);
    assert.equal(posts, 1);
  }
  let posts = 0;
  const client = { installPlugin: async () => { posts++; return { ok: true }; } };
  await assert.rejects(installRelease(client, release,
    { ...installOptions, refresh: async () => { throw failed(502); } }), /unconfirmed/);
  assert.equal(posts, 1);
  await assert.rejects(installRelease({ installPlugin: async () => { throw failed(502); } },
    { ...release, sha256: '' }, installOptions), /refused/);
});

await t.check('a 502 allows one checksum-bound relay only on the same connection', async () => {
  const { fetch, FileReader } = globalThis;
  try {
    for (const change of ['none', 'hub', 'sessionVersion', 'baseUrl', 'large']) {
      const calls = [];
      const client = { hub: {}, baseUrl: 'test', sessionVersion: 1,
        installPlugin: async (...args) => {
          calls.push(args);
          if (calls.length === 1) throw failed(502);
          return { ok: true };
        } };
      globalThis.fetch = async (url, options) => {
        assert.equal(url, release.download_url);
        assert.equal(options.credentials, 'omit');
        assert.equal(options.referrerPolicy, 'no-referrer');
        return { ok: true, blob: async () => ({ size: change === 'large' ? 1048577 : 1 }) };
      };
      globalThis.FileReader = class {
        readAsDataURL() {
          if (change !== 'none') client[change] = 'different';
          this.result = 'data:application/gzip;base64,YQ==';
          this.onload();
        }
      };
      let retries = 0;
      const run = installRelease(client, release, {
        ...installOptions, current: sameConnection(client), fallback: () => retries++,
      });
      if (change === 'none') {
        assert.equal(await run, true);
        assert.deepEqual(calls[1], ['YQ==', false, release.sha256]);
      } else {
        await assert.rejects(run, /unconfirmed|too_large/);
        assert.equal(calls.length, 1);
      }
      assert.equal(retries, 1);
      assert.deepEqual(calls[0], [release.download_url, false, release.sha256]);
    }
  } finally {
    Object.assign(globalThis, { fetch, FileReader });
  }
});

await t.check('recovery retains the details and hides all plugin actions', async () => {
  const card = make('pl-card');
  const extra = make('pl-extra'), primary = make('pl-primary');
  extra.appendChild(make('btn-danger', 'button'));
  primary.appendChild(make('btn-plugin-start', 'button'));
  card.append(primary, extra);
  presentCard(card, { ...device, update_pending: true, incompatible_reason: 'Use recovery' }, true, tr);
  await card.querySelector('.pl-more').click();
  assert.equal(card.querySelector('.btn-plugin-start'), null);
  assert.equal(card.querySelector('.btn-danger'), null);
  assert.equal(card.querySelector('.pl-warning').textContent, 'Use recovery');
});

t.finish();
