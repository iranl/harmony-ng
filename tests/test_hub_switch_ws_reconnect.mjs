// Issue #456: switching hubs in updateHub() must reconnect the WebSocket
// and drop pending WebSocket requests for the old hub.
import assert from 'node:assert/strict';
import { HarmonyClientCore as AndroidClientCore } from '../android-app/src/api/api_core.js';
import { HarmonyClientCore as FrontendClientCore } from '../frontend/src/api/client.js';
import { HarmonyClientActivitiesDevices } from '../android-app/src/api/api_activities_devices.js';
import { createActivitiesApi } from '../frontend/src/api/activities.js';
import { createDevicesApi } from '../frontend/src/api/devices.js';

let failures = 0;
async function check(name, fn) {
  try {
    await fn();
    console.log(`    ok   ${name}`);
  } catch (err) {
    failures++;
    console.log(`    FAIL ${name}: ${err.message}`);
  }
}

function installFakeWebSocket() {
  const sockets = [];
  class FakeWebSocket {
    static CONNECTING = 0;
    static OPEN = 1;
    static CLOSING = 2;
    static CLOSED = 3;

    constructor(url) {
      this.url = url;
      this.readyState = FakeWebSocket.OPEN;
      this.sent = [];
      this.closed = false;
      this.onopen = null;
      this.onmessage = null;
      this.onclose = null;
      this.onerror = null;
      sockets.push(this);
    }

    send(data) {
      this.sent.push(data);
    }

    close() {
      this.closed = true;
      this.readyState = FakeWebSocket.CLOSED;
    }
  }
  const prev = globalThis.WebSocket;
  globalThis.WebSocket = FakeWebSocket;
  return {
    sockets,
    restore() {
      globalThis.WebSocket = prev;
    }
  };
}

for (const [label, ClientCore] of [
  ['android-app', AndroidClientCore],
  ['frontend', FrontendClientCore],
]) {
  console.log(`[-] ${label} WebSocket hub-switch reconnect`);

  await check(`${label}: updateHub reconnects WebSocket when switching hubs`, async () => {
    const fake = installFakeWebSocket();
    try {
      const client = new ClientCore({ host: '10.0.0.1', port: 8089, token: 'tokA' });
      assert.equal(fake.sockets.length, 1);
      const wsA = fake.sockets[0];
      assert.equal(wsA.url, 'ws://10.0.0.1:8089/?token=tokA');

      client.updateHub({ host: '10.0.0.2', port: 8089, token: 'tokB' });
      assert.equal(wsA.closed, true, 'old hub socket must be closed');
      assert.equal(wsA.onmessage, null, 'old hub socket onmessage must be cleared');
      assert.equal(fake.sockets.length, 2, 'must open a new socket for the new hub');
      const wsB = fake.sockets[1];
      assert.equal(wsB.url, 'ws://10.0.0.2:8089/?token=tokB');
      assert.equal(client.ws, wsB);

      client.disconnectWebSocket();
    } finally {
      fake.restore();
    }
  });

  await check(`${label}: switching hubs drops pending WS requests for the old hub`, async () => {
    const fake = installFakeWebSocket();
    try {
      const client = new ClientCore({ host: '10.0.0.1', port: 8089 });
      const wsA = fake.sockets[0];

      const pendingCmd = client.sendWsCommand('start_activity', { activityId: '1' });
      const pendingPing = client.ping(5000);
      assert.equal(client.wsPendingReqs.size, 2);
      assert.equal(wsA.sent.length, 2);

      client.updateHub({ host: '10.0.0.2', port: 8089 });
      assert.equal(client.wsPendingReqs.size, 0, 'pending requests must be cleared');

      await assert.rejects(pendingCmd, /Hub changed/);
      await assert.rejects(pendingPing, /Hub changed/);

      client.disconnectWebSocket();
    } finally {
      fake.restore();
    }
  });

  await check(`${label}: updateHub keeps open socket when hub and token are unchanged`, async () => {
    const fake = installFakeWebSocket();
    try {
      const client = new ClientCore({ host: '10.0.0.1', port: 8089, token: 'tokA' });
      assert.equal(fake.sockets.length, 1);
      const wsA = fake.sockets[0];

      client.updateHub({ host: '10.0.0.1', port: 8089, token: 'tokA' });
      assert.equal(wsA.closed, false, 'unchanged hub should keep existing open socket');
      assert.equal(fake.sockets.length, 1);

      client.updateHub({ host: '10.0.0.1', port: 8089, token: 'tokA-new' });
      assert.equal(wsA.closed, true, 'changed token must reconnect socket');
      assert.equal(fake.sockets.length, 2);
      assert.equal(fake.sockets[1].url, 'ws://10.0.0.1:8089/?token=tokA-new');

      client.updateHub(null);
      assert.equal(fake.sockets[1].closed, true);
      assert.equal(client.ws, null);
    } finally {
      fake.restore();
    }
  });
}

// The commands try HTTP when the WebSocket fails: not after a hub switch, where HTTP is the new hub
const frontendApi = (hub) => {
  const client = new FrontendClientCore(hub);
  return Object.assign(client, createActivitiesApi(client), createDevicesApi(client));
};
for (const [label, makeClient] of [
  ['android-app', (hub) => new HarmonyClientActivitiesDevices(hub)],
  ['frontend', frontendApi],
]) {
  for (const [name, send] of [
    ['startActivity', (c) => c.startActivity('1')],
    ['stopActivity', (c) => c.stopActivity()],
    ['cancelActivity', (c) => c.cancelActivity()],
    ['sendCommand', (c) => c.sendCommand('7', 'PowerOff')],
  ]) {
    await check(`${label}: ${name} waiting at a hub switch is not sent to the new hub`, async () => {
      const fake = installFakeWebSocket();
      const prevFetch = globalThis.fetch;
      const http = [];
      globalThis.fetch = async (url) => {
        http.push(String(url));
        return new Response('{"ok":true}', { status: 200 });
      };
      try {
        const client = makeClient({ host: '10.0.0.1', port: 8089, token: 'tokA' });
        let pending = send(client);
        client.updateHub({ host: '10.0.0.2', port: 8089, token: 'tokB' });
        await assert.rejects(pending, (err) => err.hubChanged === true);
        assert.deepEqual(http, [], 'no HTTP request to the new hub');

        // the same hub with a new token: the HTTP fallback stays
        pending = send(client);
        client.updateHub({ host: '10.0.0.2', port: 8089, token: 'tokC' });
        client.ws.readyState = WebSocket.CONNECTING; // as a real new socket
        await pending;
        assert.equal(http.length, 1);
        assert.match(http[0], /^http:\/\/10\.0\.0\.2:8089\//);
        client.disconnectWebSocket();
      } finally {
        globalThis.fetch = prevFetch;
        fake.restore();
      }
    });
  }
}

// Legacy web UI: sendCommand sends a command again over HTTP only when the Hub did not get it (a
// lost connection) or does not know send_command. An answer with an error (a refusal, the
// integration's own error such as "Service call failed", 502, 504) means the Hub got it: sending
// it again could run a toggle or a script twice (review of #553).
console.log('[-] android-app sendCommand: HTTP fallback only when the Hub did not answer');
for (const [what, answer, fallback] of [
  ['the integration\'s error (502)', { ok: false, code: 502, error: 'Service call failed' }, false],
  ['no answer from Home Assistant (504)', { ok: false, code: 504, error: 'Home Assistant did not answer' }, false],
  ['a send that failed on the Hub (500)', { ok: false, code: 500, error: 'IR transmit failed' }, false],
  ['a Hub without send_command', { ok: false, code: 400, error: 'Unknown action' }, true],
]) {
  await check(`android-app: sendCommand after ${what}: ${fallback ? 'sent again over HTTP' : 'not sent again'}`, async () => {
    const fake = installFakeWebSocket();
    const prevFetch = globalThis.fetch;
    const http = [];
    globalThis.fetch = async (url) => {
      http.push(String(url));
      return new Response('{"ok":true}', { status: 200 });
    };
    try {
      const client = new HarmonyClientActivitiesDevices({ host: '10.0.0.1', port: 8089, token: 'tokA' });
      const pending = client.sendCommand('7', 'PowerToggle');
      const sent = JSON.parse(client.ws.sent[0]);
      client.ws.onmessage({ data: JSON.stringify({ type: 'ack', action: 'send_command', msgId: sent.msgId, ...answer }) });
      if (fallback) {
        await pending;
        assert.equal(http.length, 1);
      } else {
        await assert.rejects(pending, (err) => err.message === answer.error);
        assert.deepEqual(http, [], 'sent again over HTTP');
      }
      client.disconnectWebSocket();
    } finally {
      globalThis.fetch = prevFetch;
      fake.restore();
    }
  });
}
await check('android-app: sendCommand whose connection is lost before the answer: sent over HTTP', async () => {
  const fake = installFakeWebSocket();
  const prevFetch = globalThis.fetch;
  const http = [];
  globalThis.fetch = async (url) => {
    http.push(String(url));
    return new Response('{"ok":true}', { status: 200 });
  };
  try {
    const client = new HarmonyClientActivitiesDevices({ host: '10.0.0.1', port: 8089, token: 'tokA' });
    const pending = client.sendCommand('7', 'PowerToggle');
    client.ws.readyState = WebSocket.CLOSED;
    client.disconnectWebSocket();
    await pending;
    assert.equal(http.length, 1);
  } finally {
    globalThis.fetch = prevFetch;
    fake.restore();
  }
});

if (failures > 0) {
  process.exit(1);
}
console.log('[+] WebSocket hub-switch reconnect: all checks passed');
