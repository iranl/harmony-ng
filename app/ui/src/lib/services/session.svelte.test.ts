import { describe, expect, it, vi } from 'vitest';
import { HubError, HubHttpClient } from './http';
import {
  appTokenIdKey,
  SESSION_TOKEN_KEY,
  SessionStore,
  SignInError,
  sessionTokenKey,
  type SessionHub,
} from './session.svelte';
import { memoryStore } from '../../test/memory-storage';

function json(status: number, body: unknown): Response {
  return new Response(JSON.stringify(body), {
    status,
    headers: { 'Content-Type': 'application/json' },
  });
}

/** A real HubHttpClient on a scripted fetch: the 401 hook and the token are the real ones. */
function setup(
  replies: Record<string, (init: RequestInit) => Response>,
  token?: string,
  hub?: SessionHub,
) {
  const fetch = vi.fn(async (url: string, init: RequestInit) => {
    const reply = replies[`${init.method} ${url}`];
    if (!reply) throw new TypeError('Failed to fetch');
    return reply(init);
  });
  const http = new HubHttpClient({ fetch });
  const storage = memoryStore();
  if (token) storage.set(SESSION_TOKEN_KEY, token);
  return { session: new SessionStore(http, storage, hub), http, storage, fetch };
}

const me = (body: object) => () => json(200, { ok: true, ...body });

describe('SessionStore', () => {
  it('keeps native grants isolated from saved browser sessions on start and sign-out', async () => {
    const { http, storage } = setup(
      {
        'GET /api/auth/me': me({ auth_enabled: true, authenticated: true, role: 'user' }),
      },
      'browser-only',
    );
    http.setToken('native-only');
    const native = { signOut: vi.fn(async () => http.setToken(null)) };
    const session = new SessionStore(http, storage, undefined, native);
    await session.start();
    expect(http.token).toBe('Bearer native-only');
    expect(session.role).toBe('user');
    await expect(session.signIn('guest', 'fixture')).rejects.toThrow('native');
    await session.signOut();
    expect(native.signOut).toHaveBeenCalledOnce();
    expect(http.token).toBeNull();
    expect(storage.get(SESSION_TOKEN_KEY)).toBe('browser-only');
    expect(session.status).toBe('signed-out');
  });

  it('is open when sign-in is off on the Hub', async () => {
    const { session } = setup({
      'GET /api/auth/me': me({ auth_enabled: false, authenticated: false }),
    });

    await session.start();

    expect(session.status).toBe('open');
    expect(session.role).toBe('admin');
  });

  it('restores the stored token and the account it belongs to', async () => {
    const { session, http, fetch } = setup(
      {
        'GET /api/auth/me': me({
          auth_enabled: true,
          authenticated: true,
          username: 'guest',
          role: 'user',
        }),
      },
      'hht_stored',
    );

    await session.start();

    expect(http.token).toBe('Bearer hht_stored');
    expect(new Headers(fetch.mock.calls[0][1].headers).get('Authorization')).toBe(
      'Bearer hht_stored',
    );
    expect([session.status, session.username, session.role]).toEqual([
      'signed-in',
      'guest',
      'user',
    ]);
  });

  it('ends a stored session the Hub refuses', async () => {
    const { session, http, storage } = setup(
      { 'GET /api/auth/me': () => json(401, { ok: false, error: 'Unauthorized' }) },
      'hht_expired',
    );

    await session.start();

    expect(session.status).toBe('signed-out');
    expect(http.token).toBeNull();
    expect(storage.get(SESSION_TOKEN_KEY)).toBeNull();
  });

  it('is signed out when sign-in is on and no token is stored', async () => {
    const { session } = setup({
      'GET /api/auth/me': me({ auth_enabled: true, authenticated: false }),
    });

    await session.start();

    expect(session.status).toBe('signed-out');
  });

  it('stays unknown while the Hub is out of reach', async () => {
    const { session, storage } = setup({}, 'hht_kept');

    await session.start();

    expect(session.status).toBe('unknown');
    expect(storage.get(SESSION_TOKEN_KEY)).toBe('hht_kept');
  });

  it('shares a read under way and reads again once it is back', async () => {
    const { session, fetch } = setup(
      {
        'GET /api/auth/me': me({ auth_enabled: true, authenticated: true, username: 'alice' }),
      },
      'hht_kept',
    );

    const first = session.start();
    const second = session.refresh();
    await Promise.all([first, second]);
    expect(fetch).toHaveBeenCalledOnce();
    expect(session.status).toBe('signed-in');

    await session.refresh();
    expect(fetch).toHaveBeenCalledTimes(2);
  });

  it('reads again when the token changed during a read', async () => {
    const { session, http, fetch } = setup(
      {
        'GET /api/auth/me': me({ auth_enabled: true, authenticated: true, username: 'alice' }),
      },
      'hht_kept',
    );

    const first = session.start();
    http.setToken('hht_new');
    await Promise.all([first, session.refresh()]);

    expect(fetch).toHaveBeenCalledTimes(2);
    expect(session.status).toBe('signed-in');
  });

  it('signs in, keeps the token and sends it without the old one', async () => {
    const { session, http, storage, fetch } = setup({
      'POST /api/auth/token': () =>
        json(200, {
          ok: true,
          access_token: 'hht_new',
          token_type: 'Bearer',
          expires_in: 86400,
          username: 'admin',
          role: 'admin',
        }),
    });
    // A token the Hub no longer knows, not ended yet (the socket was refused): the login must not
    // carry it, or the Hub would answer 401 before the open login route.
    http.setToken('hht_stale');

    await session.signIn('admin', 'secret');

    const [, init] = fetch.mock.calls[0];
    expect(JSON.parse(String(init.body))).toEqual({ username: 'admin', password: 'secret' });
    expect(new Headers(init.headers).has('Authorization')).toBe(false);
    expect(http.token).toBe('Bearer hht_new');
    expect(storage.get(SESSION_TOKEN_KEY)).toBe('hht_new');
    expect([session.status, session.username, session.role]).toEqual([
      'signed-in',
      'admin',
      'admin',
    ]);
  });

  it.each([
    [401, { ok: false, error: 'Invalid username or password' }, { reason: 'invalid' }],
    [429, { ok: false, retry_after: 8 }, { reason: 'locked', retryAfter: 8 }],
    [
      500,
      { ok: false, error: 'users.json unreadable' },
      { reason: 'failed', message: 'users.json unreadable' },
    ],
  ])('a sign-in answered %i fails with its reason', async (status, body, failure) => {
    const { session } = setup({ 'POST /api/auth/token': () => json(status, body) });

    const error = await session.signIn('admin', 'wrong').catch((e: unknown) => e);

    expect(error).toBeInstanceOf(SignInError);
    expect((error as SignInError).failure).toEqual(failure);
    expect(session.status).not.toBe('signed-in');
  });

  it('a sign-in that cannot reach the Hub says so', async () => {
    const { session } = setup({});

    const error = await session.signIn('admin', 'secret').catch((e: unknown) => e);

    expect((error as SignInError).failure).toEqual({ reason: 'unreachable' });
  });

  it('ends the session on any later 401, so the card opens over the screen', async () => {
    const { session, http, storage } = setup(
      {
        'GET /api/auth/me': me({ auth_enabled: true, authenticated: true, username: 'admin' }),
        'GET /api/devices': () => json(401, { ok: false, error: 'Unauthorized' }),
      },
      'hht_valid',
    );
    await session.start();
    expect(session.status).toBe('signed-in');

    await expect(http.get('/api/devices')).rejects.toBeInstanceOf(HubError);

    expect(session.status).toBe('signed-out');
    expect(storage.get(SESSION_TOKEN_KEY)).toBeNull();
  });

  const signedIn = me({ auth_enabled: true, authenticated: true, username: 'admin' });

  it('signs out here first, then on the Hub with the token it held', async () => {
    let whenAsked: unknown[] = [];
    const { session, http, storage, fetch } = setup(
      {
        'GET /api/auth/me': signedIn,
        'POST /api/auth/logout': () => {
          whenAsked = [session.status, storage.get(SESSION_TOKEN_KEY)];
          return json(200, { ok: true });
        },
      },
      'hht_valid',
    );
    await session.start();

    await session.signOut();

    expect(whenAsked).toEqual(['signed-out', null]);
    const [url, init] = fetch.mock.calls[1];
    expect(url).toBe('/api/auth/logout');
    expect(new Headers(init.headers).get('Authorization')).toBe('Bearer hht_valid');
    expect([session.status, session.username, http.token]).toEqual(['signed-out', null, null]);
  });

  it.each([
    ['refuses', { 'POST /api/auth/logout': () => json(401, { ok: false }) }],
    ['is out of reach', {}],
  ])('stays signed out when the Hub %s the logout', async (_case, logout) => {
    const { session, storage } = setup({ 'GET /api/auth/me': signedIn, ...logout }, 'hht_valid');
    await session.start();

    await session.signOut();

    expect(session.status).toBe('signed-out');
    expect(storage.get(SESSION_TOKEN_KEY)).toBeNull();
  });

  it('asks the Hub nothing when there is no token to end', async () => {
    const { session, fetch } = setup({});

    await session.signOut();

    expect(fetch).not.toHaveBeenCalled();
    expect(session.status).toBe('signed-out');
  });

  it('ignores an answer about a token replaced meanwhile', async () => {
    let answer: (response: Response) => void = () => {};
    const { session, http } = setup({
      'GET /api/auth/me': () => json(200, {}),
    });
    const pending = new Promise<Response>((resolve) => (answer = resolve));
    vi.spyOn(http, 'get').mockImplementationOnce(async () => {
      const response = await pending;
      return response.json();
    });

    const refresh = session.start();
    http.setToken('hht_signed_in_meanwhile');
    answer(json(200, { ok: true, auth_enabled: true, authenticated: false }));
    await refresh;

    expect(session.status).toBe('unknown');
    expect(http.token).toBe('Bearer hht_signed_in_meanwhile');
  });

  describe('the app token of a saved Hub', () => {
    const hub = { tokenKey: sessionTokenKey('hub-b'), tokenIdKey: appTokenIdKey('hub-b') };

    it('signs in once and keeps an access token with its id, never the password', async () => {
      const { session, http, storage, fetch } = setup(
        {
          'POST /api/auth/token': () =>
            json(200, { ok: true, access_token: 'hht_once', username: 'bob', role: 'user' }),
          'GET /api/auth/me': me({ auth_enabled: true, authenticated: true }),
          'POST /api/auth/tokens': () =>
            json(201, { ok: true, id: 'tok_b', name: 'n', role: 'user', token: 'pat_b' }),
          'POST /api/auth/logout': () => json(200, { ok: true }),
        },
        undefined,
        hub,
      );

      await session.signIn('bob', 'secret');

      expect([storage.get(hub.tokenKey), storage.get(hub.tokenIdKey)]).toEqual(['pat_b', 'tok_b']);
      expect(http.token).toBe('Bearer pat_b');
      expect([session.status, session.username, session.role]).toEqual([
        'signed-in',
        'bob',
        'user',
      ]);
      expect(fetch.mock.calls.map(([url, init]) => `${init.method} ${url}`)).toContain(
        'POST /api/auth/logout',
      );
      expect(JSON.stringify(storage.keys().map((key) => storage.get(key)))).not.toContain('secret');
    });

    it('deletes the access token on the Hub when signing out', async () => {
      const { session, storage, fetch } = setup(
        { 'GET /api/auth/me': signedIn, 'DELETE /api/auth/tokens?id=tok_b': () => json(200, {}) },
        undefined,
        hub,
      );
      storage.set(hub.tokenKey, 'pat_b');
      storage.set(hub.tokenIdKey, 'tok_b');
      await session.start();

      await session.signOut();

      const [url, init] = fetch.mock.calls.at(-1)!;
      expect(`${init.method} ${url}`).toBe('DELETE /api/auth/tokens?id=tok_b');
      expect(new Headers(init.headers).get('Authorization')).toBe('Bearer pat_b');
      expect([storage.get(hub.tokenKey), storage.get(hub.tokenIdKey)]).toEqual([null, null]);
    });
  });

  describe('one session per Hub', () => {
    const hubB = sessionTokenKey('hub-b');

    it('keeps the active Hub token under its own key', async () => {
      const { session, http, storage } = setup(
        {
          'GET /api/auth/me': signedIn,
          'POST /api/auth/token': () =>
            json(200, { ok: true, access_token: 'hht_b2', username: 'admin', role: 'admin' }),
          'GET /api/devices': () => json(401, { ok: false }),
        },
        'hht_page',
        { tokenKey: hubB },
      );
      storage.set(hubB, 'hht_b');

      await session.start();
      expect(http.token).toBe('Bearer hht_b');

      await session.signIn('admin', 'secret');
      expect([storage.get(hubB), storage.get(SESSION_TOKEN_KEY)]).toEqual(['hht_b2', 'hht_page']);

      await http.get('/api/devices').catch(() => {});
      expect([storage.get(hubB), storage.get(SESSION_TOKEN_KEY)]).toEqual([null, 'hht_page']);
    });

    it('keeps a token answered by the Hub it left meanwhile out of the new Hub', async () => {
      let answer: (response: Response) => void = () => {};
      const hub = { tokenKey: SESSION_TOKEN_KEY };
      const { session, http, storage, fetch } = setup({}, undefined, hub);
      fetch.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));

      const signingIn = session.signIn('admin', 'secret');
      http.setBaseUrl('http://hub-b.local:8089');
      hub.tokenKey = hubB;
      answer(json(200, { ok: true, access_token: 'hht_a', username: 'admin', role: 'admin' }));
      await signingIn;

      expect([storage.get(hubB), storage.get(SESSION_TOKEN_KEY)]).toEqual([null, null]);
      expect(http.token).toBeNull();
      expect(session.status).toBe('unknown');
    });

    it('takes the session of the Hub that became active', async () => {
      const hub = { tokenKey: SESSION_TOKEN_KEY };
      const { session, http, storage } = setup({ 'GET /api/auth/me': signedIn }, 'hht_page', hub);
      storage.set(hubB, 'hht_b');
      await session.start();

      hub.tokenKey = hubB;
      const answered = session.useHub();

      expect([http.token, session.status]).toEqual(['Bearer hht_b', 'unknown']);
      await answered;
      expect(session.status).toBe('signed-in');
    });

    it('ignores an answer about the Hub it left meanwhile', async () => {
      let answer: (response: Response) => void = () => {};
      const { session, http } = setup({});
      const pending = new Promise<Response>((resolve) => (answer = resolve));
      vi.spyOn(http, 'get').mockImplementationOnce(async () => (await pending).json());

      const refresh = session.start();
      http.setBaseUrl('http://hub-b.local:8089');
      answer(json(200, { ok: true, auth_enabled: true, authenticated: false }));
      await refresh;

      expect(session.status).toBe('unknown');
    });

    it('reads the Hub it switched to while a read of the previous one is under way', async () => {
      let answer: (response: Response) => void = () => {};
      const { session, http, fetch } = setup({
        'GET http://hub-b.local:8089/api/auth/me': signedIn,
      });
      fetch.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));

      const first = session.start();
      http.setBaseUrl('http://hub-b.local:8089');
      const second = session.useHub();
      answer(json(200, { ok: true, auth_enabled: true, authenticated: false }));
      await Promise.all([first, second]);

      expect(fetch).toHaveBeenCalledTimes(2);
      expect(session.status).toBe('signed-in');
    });
  });
});
