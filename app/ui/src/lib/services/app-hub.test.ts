import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { APP_STORAGE_PREFIX } from './storage';

/** The app's singletons, fresh for each test, on a scripted fetch whose Hubs answer signed in. */
async function loadApp() {
  vi.resetModules();
  const fetch = vi.fn(async () =>
    Response.json({ ok: true, auth_enabled: true, authenticated: true, username: 'admin' }),
  );
  vi.stubGlobal('fetch', fetch);
  const app = await import('./app-hub');
  const hub = app.configureAppHub();
  const retry = vi.spyOn(hub, 'retry').mockImplementation(() => {});
  return { ...app, fetch, retry };
}

const stored = (key: string) => localStorage.getItem(APP_STORAGE_PREFIX + key);
const store = (key: string, value: string) => localStorage.setItem(APP_STORAGE_PREFIX + key, value);

beforeEach(() => localStorage.clear());
afterEach(() => {
  vi.unstubAllGlobals();
  localStorage.clear();
});

describe('the active Hub of the app', () => {
  it('leaves a native selection and its browser records alone during browser Hub actions', async () => {
    vi.doMock('./auth.svelte', () => ({ getAuth: () => ({ signOut: vi.fn() }) }));
    try {
      const app = await loadApp();
      const other = app.appHubs().add('Other', 'other.local');
      store(`session.token.${other.id}`, 'other-fixture');
      app.appHubHttp.setBaseUrl('http://selected.local:8089');
      app.appHubHttp.setToken('native-fixture');
      expect(await app.selectAppHub(other.id)).toBe(false);
      await app.reloadAppHub();
      expect(await app.removeAppHub(other.id)).toBe(false);
      expect(() => app.hubClient(other.url)).toThrow('native Hub picker');
      expect(app.appHubHttp.baseUrl).toBe('http://selected.local:8089');
      expect(app.appHubHttp.token).toBe('Bearer native-fixture');
      expect(stored(`session.token.${other.id}`)).toBe('other-fixture');
      expect(app.fetch).not.toHaveBeenCalled();
      expect(app.retry).not.toHaveBeenCalled();
    } finally {
      vi.doUnmock('./auth.svelte');
    }
  });

  it('starts on the Hub chosen last time', async () => {
    store('hubs.saved', JSON.stringify([{ id: 'hub-b', name: 'B', url: 'http://b.local:8089' }]));
    store('hubs.active', 'hub-b');

    const { appHubHttp } = await loadApp();

    expect(appHubHttp.baseUrl).toBe('http://b.local:8089');
  });

  it('moves the client and the session to the chosen Hub, with its own token', async () => {
    const { appHubs, appHubHttp, appSession, selectAppHub, fetch, retry } = await loadApp();
    const hub = appHubs().add('B', 'b.local');
    store(`session.token.${hub.id}`, 'hht_b');

    expect(await selectAppHub(hub.id)).toBe(true);

    expect(appHubHttp.baseUrl).toBe('http://b.local:8089');
    expect(appHubHttp.token).toBe('Bearer hht_b');
    expect(fetch).toHaveBeenLastCalledWith('http://b.local:8089/api/auth/me', expect.anything());
    expect(appSession().status).toBe('signed-in');
    // The new token already reconnects the Hub store.
    expect(retry).not.toHaveBeenCalled();
  });

  it('drops the previous token and reconnects to a Hub without a saved session', async () => {
    const { appHubs, appHubHttp, selectAppHub, retry } = await loadApp();
    const hub = appHubs().add('B', 'b.local');
    appHubHttp.setToken('previous');
    await selectAppHub(hub.id);
    expect(appHubHttp.token).toBeNull();
    expect(retry).toHaveBeenCalledOnce();
  });

  it('reconnects the Hub store itself when the token stays the same', async () => {
    const { appHubs, appHubHttp, selectAppHub, retry } = await loadApp();
    const hub = appHubs().add('B', 'b.local');

    await selectAppHub(hub.id);

    expect(appHubHttp.token).toBeNull();
    expect(retry).toHaveBeenCalledOnce();
  });

  it('neither reads the session again nor reconnects for the Hub already in use', async () => {
    const { appHubs, selectAppHub, fetch, retry } = await loadApp();
    const hub = appHubs().add('B', 'b.local');
    await selectAppHub(hub.id);
    const reads = fetch.mock.calls.length;

    expect(await selectAppHub(hub.id)).toBe(true);
    expect(await selectAppHub(hub.id)).toBe(true);

    expect(fetch).toHaveBeenCalledTimes(reads);
    expect(retry).toHaveBeenCalledOnce();
  });

  it('changes nothing for an unknown Hub', async () => {
    const { appHubHttp, selectAppHub, retry } = await loadApp();

    expect(await selectAppHub('hub-unknown')).toBe(false);

    expect(appHubHttp.baseUrl).toBe('');
    expect(retry).not.toHaveBeenCalled();
  });

  it('goes back to the page Hub when the active Hub is removed', async () => {
    const { appHubs, appHubHttp, removeAppHub, selectAppHub } = await loadApp();
    store('session.token', 'hht_page');
    const hub = appHubs().add('B', 'b.local');
    await selectAppHub(hub.id);

    await removeAppHub(hub.id);

    expect([appHubHttp.baseUrl, appHubHttp.token]).toEqual(['', 'Bearer hht_page']);
    expect(stored('hubs.saved')).toBe('[]');
  });

  it.each([
    ['deleted', 200, true],
    ['refused', 503, false],
  ])(
    'deletes the app token of a removed Hub on that Hub first, and forgets it when %s',
    async (_case, status, revoked) => {
      const { appHubs, removeAppHub, fetch } = await loadApp();
      const hub = appHubs().add('B', 'b.local');
      appHubs().saveLogin(hub.id, { token: 'pat_b', tokenId: 'tok_b' });
      fetch.mockImplementationOnce(async () => Response.json({ ok: status === 200 }, { status }));

      expect(await removeAppHub(hub.id)).toBe(revoked);

      const [url, init] = fetch.mock.calls.at(-1) as unknown as [string, RequestInit];
      expect(`${init.method} ${url}`).toBe('DELETE http://b.local:8089/api/auth/tokens?id=tok_b');
      expect(new Headers(init.headers).get('Authorization')).toBe('Bearer pat_b');
      expect([stored(`session.token.${hub.id}`), stored(`session.token_id.${hub.id}`)]).toEqual([
        null,
        null,
      ]);
    },
  );
});
