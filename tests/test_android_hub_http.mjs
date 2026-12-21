import assert from 'node:assert/strict';
import { hubFetch } from '../android-app/src/hub_http.js';
import { HarmonyClientCore } from '../android-app/src/api/api_core.js';

const url = 'http://hub.local:8089/health';
const calls = [];
let reply = { status: 200, data: { service: 'hub_daemon' } };
const request = async options => {
  calls.push(options);
  if (reply instanceof Error) throw reply;
  return reply;
};
globalThis.Capacitor = { getPlatform: () => 'android', Plugins: { CapacitorHttp: { request } } };
let webCalls = 0;
globalThis.fetch = async () => { webCalls++; return new Response('web'); };

assert.equal((await HarmonyClientCore.checkHubHealth('hub.local', 8089, 800)).ok, true);
assert.equal(calls[0].url, url);
assert.equal(calls[0].connectTimeout, 800);
assert.equal(calls[0].disableRedirects, true);

reply = { status: 401, data: { error: 'denied' } };
const options = { method: 'POST', body: '{"id":"1"}', headers: { Authorization: 'Bearer test' } };
const res = await hubFetch(url, options);
assert.equal(res.status, 401);
assert.deepEqual(await res.json(), reply.data);
assert.equal(calls[1].headers.authorization, options.headers.Authorization);
assert.equal(calls[1].headers['content-type'], 'application/json');
assert.equal(calls[1].data, options.body);

reply = new Error('offline');
await assert.rejects(hubFetch(url, options), /offline/);
assert.equal(calls.length, 3);
assert.equal(webCalls, 0);

const controller = new AbortController();
controller.abort();
await assert.rejects(hubFetch(url, { signal: controller.signal }), { name: 'AbortError' });
assert.equal(calls.length, 3);
assert.equal(await (await hubFetch('/health')).text(), 'web');
globalThis.Capacitor.getPlatform = () => 'web';
assert.equal(await (await hubFetch(url)).text(), 'web');
assert.equal(webCalls, 2);

// A late native result must not trigger a retry after the caller has cancelled.
globalThis.Capacitor.getPlatform = () => 'android';
const waiting = new AbortController();
let finish;
reply = new Promise(resolve => { finish = resolve; });
const pending = hubFetch(url, { ...options, signal: waiting.signal });
waiting.abort();
await assert.rejects(pending, { name: 'AbortError' });
finish({ status: 200, data: 'late' });
assert.equal(calls.length, 4);
assert.equal(webCalls, 2);

reply = { status: 204, data: '' };
const empty = await hubFetch(url, options);
assert.equal(empty.status, 204);
assert.equal(empty.body, null);
assert.equal(calls.length, 5);

for (const timeout of [0, null, undefined]) {
  await hubFetch(url, { ...options, timeout, headers: { 'content-type': 'text/plain' } });
  const sent = calls.at(-1);
  assert.deepEqual(sent.headers, { 'content-type': 'text/plain' });
  assert.equal(sent.connectTimeout, 12000);
  assert.equal(sent.readTimeout, 12000);
}
reply = { status: 200, headers: { 'Content-Type': 'image/png' }, data: 'AP+A\nAQ==' };
const binary = await hubFetch(url, { responseType: 'arraybuffer' });
assert.equal(calls.at(-1).responseType, 'arraybuffer');
assert.equal(binary.headers.get('content-type'), 'image/png');
assert.deepEqual([...new Uint8Array(await binary.arrayBuffer())], [0, 255, 128, 1]);
reply = { status: 401, data: 'access denied' };
assert.equal(await (await hubFetch(url, { responseType: 'arraybuffer' })).text(), 'access denied');

const { syncIconsFromHub } = await import('../android-app/src/icon-cache.js');
reply = { status: 404, data: 'missing' };
const client = { getHeaders: () => options.headers, getIcons: async () => ['test.png'] };
await syncIconsFromHub('http://hub.local:8089', client);
assert.equal(calls.at(-2).url, 'http://hub.local:8089/api/icons/archive');
assert.equal(calls.at(-2).headers.authorization, options.headers.Authorization);
assert.equal(calls.at(-1).url, 'http://hub.local:8089/assets/icons/test.png');
assert.equal(calls.at(-1).responseType, 'arraybuffer');
assert.equal(webCalls, 2);
