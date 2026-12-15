// Legacy web client from android-app/. No hardware, network, or real credentials.
import { readFileSync } from 'node:fs';
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

installFakeDom();
await allowJsonImports();
const { HarmonyClient } = await import('../android-app/src/api.js');
const test = makeChecker('Browser session');
location.host = '127.0.0.1:8089';
globalThis.CustomEvent ??= class extends Event {};
let prompts = 0;
window.addEventListener('harmony:unauthorized', () => prompts++);
globalThis.WebSocket = class {
  static OPEN = 1;
  readyState = 1;
  sent = [];
  close() { this.readyState = 3; }
  send(data) { this.sent.push(JSON.parse(data)); }
  fail(error) {
    const msgId = this.sent.at(-1).msgId;
    this.onmessage({ data: JSON.stringify({ msgId, ok: false, error }) });
  }
};

const key = 'harmony_auth_token';
const json = (body, status = 200) => new Response(JSON.stringify(body), { status });
function session() {
  prompts = 0;
  localStorage.clear();
  localStorage.setItem(key, 'fixture-old');
  localStorage.setItem('harmony_auth_user', 'viewer');
  localStorage.setItem('harmony_auth_role', 'user');
  globalThis.fetch = async () => { throw new TypeError('offline'); };
  return new HarmonyClient();
}

await test.check('401 ends one session once and stops even forced socket retries', async () => {
  const client = session();
  const socket = client.ws;
  client.scheduleWsReconnect();
  globalThis.fetch = async () => json({}, 401);
  const rejected = await Promise.allSettled([client.getAuthMe(), client.request('/api/status')]);
  assert.deepEqual(rejected.map(r => r.reason.status), [401, 401]);
  client.connectWebSocket(true);
  client.scheduleWsReconnect();
  client.updateHub({});
  assert.equal(client.wsReconnectTimer, null);
  assert.equal(socket.readyState, 3);
  assert.equal(client.isWsConnected(), false);
  assert.equal(client.authHeader, null);
  assert.equal(prompts, 1);
  for (const name of ['token', 'user', 'role']) {
    assert.equal(localStorage.getItem('harmony_auth_' + name), null);
  }
  let writes = 0;
  globalThis.fetch = async () => { writes++; return json({ ok: true }); };
  await assert.rejects(client.startActivity('1'), { status: 401 });
  assert.equal(writes, 0);
});

await test.check('auth/me distinguishes rejection, legacy responses and open Hubs', async () => {
  const client = session();
  const me = async body => {
    globalThis.fetch = async () => json(body);
    await client.getAuthMe();
  };
  await me({ auth_enabled: true });
  await me({ auth_enabled: true, authenticated: true });
  await me({ auth_enabled: false, authenticated: false });
  assert.equal(prompts, 0);
  await me({ auth_enabled: true, authenticated: false });
  assert.equal(client.loginRequired, true);
  assert.equal(client.token, null);
  assert.equal(prompts, 1);
  await me({ auth_enabled: false, authenticated: false });
  assert.equal(client.isWsConnected(), true);
});

await test.check('offline, 503 and permissions do not discard a valid session', async () => {
  const client = session();
  await assert.rejects(client.getAuthMe(), TypeError);
  for (const status of [503, 403]) {
    globalThis.fetch = async () => json({}, status);
    await assert.rejects(client.getAuthMe(), { status });
  }
  assert.equal(prompts, 0);
  assert.equal(localStorage.getItem(key), client.token);
  assert.equal(client.authHeader, 'Bearer fixture-old');
});

await test.check('late rejection cannot sign out a new session or wipe a second tab', async () => {
  const client = session();
  let done;
  globalThis.fetch = () => new Promise(resolve => { done = resolve; });
  const pending = client.request('/api/status');
  globalThis.fetch = async () => json({ ok: true, access_token: 'fixture-new' });
  await client.login('viewer', 'fixture');
  done(json({}, 401));
  await assert.rejects(pending, { status: 401 });
  assert.equal(prompts, 0);
  assert.equal(client.token, 'fixture-new');
  assert.equal(localStorage.getItem('harmony_auth_role'), 'user');
  localStorage.setItem(key, 'other-tab');
  client.requireLogin();
  assert.equal(localStorage.getItem(key), 'other-tab');
});

await test.check('cancelled selection or malformed success cannot restore access', async () => {
  const client = session();
  client.requireLogin();
  const attempt = new AbortController();
  globalThis.fetch = async () => {
    attempt.abort();
    return json({ ok: true, access_token: 'ignore' });
  };
  await assert.rejects(client.login('viewer', 'fixture', attempt.signal));
  globalThis.fetch = async () => json({ ok: true });
  await assert.rejects(client.login('viewer', 'fixture'));
  assert.equal(client.loginRequired, true);
  assert.equal(localStorage.getItem(key), null);
});

await test.check('offline logout clears local state without claiming revocation', async () => {
  const client = session();
  assert.deepEqual(await client.logout(), { revoked: false });
  assert.equal(client.token, null);
  assert.equal(localStorage.getItem(key), null);
  assert.equal(client.loginRequired, true);
});

await test.check('dropped replies and permission errors never repeat a command over HTTP', async () => {
  for (const action of [
    c => c.startActivity('1'), c => c.stopActivity(),
    c => c.cancelActivity(), c => c.sendCommand('1', 'Up'),
  ]) {
    const client = session();
    let writes = 0;
    globalThis.fetch = async () => { writes++; return json({ ok: true }); };
    const socket = client.ws;
    const denied = action(client);
    socket.fail('Permission denied');
    await assert.rejects(denied);
    const dropped = action(client);
    client.disconnectWebSocket();
    await assert.rejects(dropped);
    assert.equal(socket.sent.length, 2);
    assert.equal(client.wsPendingReqs.size, 0);
    assert.equal(writes, 0);
  }
});

await test.check('older Hub explicitly rejecting an unknown action falls back once', async () => {
  const client = session();
  let writes = 0;
  globalThis.fetch = async () => { writes++; return json({ ok: true }); };
  const pending = client.startActivity('1');
  client.ws.fail('Unknown action');
  await pending;
  assert.equal(writes, 1);
});

await test.check('unsupported reply cannot replay into a replacement login', async () => {
  const client = session();
  let writes = 0;
  globalThis.fetch = async () => { writes++; return json({ ok: true }); };
  const pending = client.startActivity('1');
  client.ws.fail('Unknown action');
  client.updateHub({token: 'fixture-next'});
  await assert.rejects(pending);
  assert.equal(writes, 0);
  client.disconnectWebSocket();
});

await test.check('closed socket checks the session before reconnecting', async () => {
  for (const status of ['accepted', 'offline', 'revoked']) {
    const client = session();
    const socket = client.ws;
    let probes = 0;
    globalThis.fetch = async path => {
      assert.equal(path, '/api/auth/me');
      probes++;
      if (status === 'offline') throw new TypeError('offline');
      return json({ auth_enabled: true, authenticated: status === 'accepted' });
    };
    const original = globalThis.setTimeout;
    let retry;
    try {
      globalThis.setTimeout = callback => { retry = callback; return 1; };
      socket.close();
      socket.onclose();
    } finally {
      globalThis.setTimeout = original;
    }
    assert.equal(probes, 0);
    await retry();
    assert.equal(probes, 1);
    assert.equal(client.isWsConnected(), status !== 'revoked');
    assert.equal(client.loginRequired, status === 'revoked');
    assert.equal(prompts, status === 'revoked' ? 1 : 0);
    client.disconnectWebSocket();
  }
});

// Run common session vectors against HarmonyClient, without the reference reducer.
// The browser exposes a sign-in event; focus and dialog behaviour need a real DOM.
const contract = JSON.parse(readFileSync(
  new URL('./fixtures/auth_lifecycle_v1.json', import.meta.url), 'utf8'));
assert.equal(contract.schema_version, 1);

for (const id of [
  'hub_restart_ends_ram_session',
  'late_probe_cannot_restore_rejected_access',
  'session_rejected_after_password_or_role_change',
]) {
  await test.check(id, async () => {
    const scenario = contract.cases.find(c => c.id === id);
    assert.equal(scenario.model, 'http');
    const initial = { ...contract.initial_states.http, ...scenario.initial };
    assert.equal(initial.credential, 'session');
    const client = session();
    const socket = client.ws;
    const epoch = client.sessionVersion;
    assert.equal(epoch, initial.epoch);
    localStorage.setItem('harmony_auth_role', contract.baseline.http_role_names[initial.role]);
    const controls = Array.from({ length: initial.pending_controls },
      () => assert.rejects(client.sendCommand('1', 'Up')));
    assert.equal(client.wsPendingReqs.size, initial.pending_controls);

    const effects = [];
    const signIn = () => effects.push('show_sign_in');
    window.addEventListener('harmony:unauthorized', signIn);
    const remove = localStorage.removeItem;
    localStorage.removeItem = name => {
      if (name === key) effects.push('forget_rejected_credential');
      remove(name);
    };
    // A lost transport is already stopped when onclose runs. On rejection
    // the client initiates the disconnect, even if a probe is still pending.
    const disconnect = client.disconnectWebSocket.bind(client);
    client.disconnectWebSocket = () => {
      effects.push('stop_connections');
      disconnect();
    };
    const cancel = client.cancelSocketCommands.bind(client);
    client.cancelSocketCommands = () => {
      if (!effects.length && socket.readyState === 3) effects.push('stop_connections');
      cancel();
      effects.push('discard_pending_controls');
    };
    let resolveProbe, probe;
    const writes = [];
    globalThis.fetch = (path, opts) => {
      if (opts.method && opts.method !== 'GET') writes.push(path);
      if (path === '/api/auth/me') {
        effects.push('verify_current_credential');
        return new Promise(resolve => { resolveProbe = resolve; });
      }
      assert.equal(path, '/api/status');
      return Promise.resolve(json({}, 401));
    };
    try {
      for (const { event, expect, effects: expected } of scenario.steps) {
        assert.equal(event.epoch, epoch);
        effects.length = 0;
        switch (event.type) {
          case 'connection_lost': {
            // Advance only the socket retry timer. Keep the actual HTTP probe pending.
            const original = globalThis.setTimeout;
            let retry;
            try {
              globalThis.setTimeout = callback => { retry = callback; return 1; };
              socket.close();
              socket.onclose();
            } finally {
              globalThis.setTimeout = original;
            }
            probe = retry();
            await Promise.all(controls);
            break;
          }
          case 'rejected':
            if (id === 'hub_restart_ends_ram_session') {
              resolveProbe(json({ auth_enabled: true, authenticated: false }));
              await probe;
            } else {
              await assert.rejects(client.request('/api/status'), { status: 401 });
            }
            break;
          case 'accepted':
            resolveProbe(json({
              auth_enabled: true, authenticated: true,
              role: contract.baseline.http_role_names[event.role],
            }));
            await probe;
            break;
          default: assert.fail('Unmapped browser event ' + event.type);
        }
        const observed = {
          status: client.loginRequired ? 'sign_in_required' : client.isWsConnected() ? 'ready' : 'checking',
          credential: client.token ? 'session' : 'none',
          pending_controls: client.wsPendingReqs.size,
          prompt_count: prompts,
          reconnect: client.isWsConnected() ? 'connect' : 'paused',
        };
        for (const [field, value] of Object.entries(expect)) {
          assert.deepEqual(observed[field], value, field);
        }
        assert.deepEqual(effects, expected);
        assert.equal(client.wsPendingReqs.size, 0);
        assert.ok(!client.ws || client.ws === socket);
        assert.equal(client.isWsConnected(), false);
        assert.deepEqual(writes, []);
        assert.equal(socket.sent.length, initial.pending_controls);
        if (client.loginRequired) {
          assert.ok(!client.wsReconnectTimer);
          assert.equal(localStorage.getItem(key), null);
        }
      }
    } finally {
      localStorage.removeItem = remove;
      window.removeEventListener('harmony:unauthorized', signIn);
      disconnect();
    }
  });
}

test.finish();
