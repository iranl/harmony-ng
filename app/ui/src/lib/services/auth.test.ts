import { describe, expect, it, vi } from 'vitest';
import {
  appTokenName,
  parseStoredLogin,
  revokeLogin,
  signIn,
  SignInError,
  StorageCredentialStore,
} from './auth';
import { AuthSession } from './auth.svelte';
import { HubHttpClient } from './http';

type Route = (init: RequestInit) => { status: number; body?: unknown };

/** A fake Hub: `routes['POST /api/auth/token']` answers that request; records every call. */
function fakeHub(routes: Record<string, Route>) {
  const calls: Array<{ key: string; auth: string | null; body: unknown }> = [];
  const fetch = vi.fn((input: string, init: RequestInit) => {
    const key = `${init.method ?? 'GET'} ${input.replace(/^https?:\/\/[^/]+/, '')}`;
    const headers = new Headers(init.headers);
    calls.push({
      key,
      auth: headers.get('Authorization'),
      body: typeof init.body === 'string' ? JSON.parse(init.body) : undefined,
    });
    const route = routes[key];
    const { status, body } = route ? route(init) : { status: 404, body: { error: 'nope' } };
    return Promise.resolve(
      new Response(body === undefined ? '' : JSON.stringify(body), {
        status,
        headers: { 'Content-Type': 'application/json' },
      }),
    );
  });
  const http = new HubHttpClient({ baseUrl: 'http://hub:8089', fetch });
  return { http, calls };
}

const authOn: Route = () => ({ status: 401, body: { error: 'Unauthorized' } });
const login: Route = () => ({
  status: 200,
  body: { ok: true, access_token: 'hht_s', username: 'avi', role: 'admin' },
});

describe('appTokenName', () => {
  it('names the app, the device and the date', () => {
    expect(appTokenName('Avi’s Mac', new Date('2026-12-11T10:00:00Z'))).toBe(
      'Harmony-NG app (Avi’s Mac, 2026-12-11)',
    );
    expect(appTokenName('', new Date('2026-12-11T10:00:00Z'))).toBe('Harmony-NG app (2026-12-11)');
  });

  it('stays within 63 bytes', () => {
    const name = appTokenName('é'.repeat(80), new Date('2026-12-11T10:00:00Z'));
    expect(new TextEncoder().encode(name).length).toBeLessThanOrEqual(63);
  });
});

describe('signIn', () => {
  it('makes an access token, ends the session and keeps only the token', async () => {
    const { http, calls } = fakeHub({
      'GET /api/auth/me': authOn,
      'POST /api/auth/token': login,
      'POST /api/auth/tokens': () => ({
        status: 201,
        body: { ok: true, id: 'tok_1', name: 'x', role: 'admin', token: 'pat_1' },
      }),
      'POST /api/auth/logout': () => ({ status: 200, body: { ok: true } }),
    });
    const result = await signIn(http, {
      username: 'avi',
      password: 'pw',
      kind: 'token',
      tokenName: 'Harmony-NG app (Mac, 2026-12-11)',
    });
    expect(result).toEqual({
      authOff: false,
      token: 'pat_1',
      tokenId: 'tok_1',
      username: 'avi',
      role: 'admin',
    });
    expect(calls.map((call) => call.key)).toEqual([
      'GET /api/auth/me',
      'POST /api/auth/token',
      'POST /api/auth/tokens',
      'POST /api/auth/logout',
    ]);
    expect(calls[2]).toMatchObject({
      auth: 'Bearer hht_s',
      body: { name: 'Harmony-NG app (Mac, 2026-12-11)', role: 'admin' },
    });
    expect(calls[3].auth).toBe('Bearer hht_s');
    expect(http.token).toBeNull();
  });

  it('keeps the session where only admins may make tokens', async () => {
    const { http, calls } = fakeHub({
      'GET /api/auth/me': authOn,
      'POST /api/auth/token': login,
      'POST /api/auth/tokens': () => ({ status: 403, body: { error: 'Forbidden' } }),
    });
    const result = await signIn(http, { username: 'avi', password: 'pw', kind: 'token' });
    expect(result).toMatchObject({ authOff: false, token: 'hht_s', tokenId: null });
    expect(calls.some((call) => call.key === 'POST /api/auth/logout')).toBe(false);
  });

  it('keeps the session for the web UI', async () => {
    const { http, calls } = fakeHub({ 'GET /api/auth/me': authOn, 'POST /api/auth/token': login });
    const result = await signIn(http, { username: 'avi', password: 'pw', kind: 'session' });
    expect(result).toMatchObject({ token: 'hht_s', tokenId: null });
    expect(calls).toHaveLength(2);
  });

  it('needs nothing when authentication is off', async () => {
    const { http, calls } = fakeHub({
      'GET /api/auth/me': () => ({ status: 200, body: { ok: true, auth_enabled: false } }),
    });
    await expect(signIn(http, { username: 'a', password: 'b', kind: 'token' })).resolves.toEqual({
      authOff: true,
      username: 'a',
    });
    expect(calls).toHaveLength(1);
  });

  it('reports a wrong password and a locked address', async () => {
    const wrong = fakeHub({
      'GET /api/auth/me': authOn,
      'POST /api/auth/token': () => ({
        status: 401,
        body: { error: 'Invalid username or password' },
      }),
    });
    await expect(
      signIn(wrong.http, { username: 'a', password: 'b', kind: 'token' }),
    ).rejects.toMatchObject({ reason: 'invalid' });

    const locked = fakeHub({
      'GET /api/auth/me': authOn,
      'POST /api/auth/token': () => ({ status: 429, body: { error: 'Locked', retry_after: 8 } }),
    });
    const error = await signIn(locked.http, { username: 'a', password: 'b', kind: 'token' }).catch(
      (e: unknown) => e,
    );
    expect(error).toBeInstanceOf(SignInError);
    expect(error).toMatchObject({ reason: 'locked', retryAfter: 8 });
  });
});

describe('revokeLogin', () => {
  it('deletes the access token with itself', async () => {
    const { http, calls } = fakeHub({
      'DELETE /api/auth/tokens?id=tok_1': () => ({ status: 200, body: { ok: true } }),
    });
    await expect(
      revokeLogin(http, { token: 'pat_1', tokenId: 'tok_1', username: 'a', role: 'user' }),
    ).resolves.toBe(true);
    expect(calls[0].auth).toBe('Bearer pat_1');
  });

  it('counts a token the Hub no longer knows as gone', async () => {
    const { http } = fakeHub({ 'POST /api/auth/logout': authOn });
    await expect(
      revokeLogin(http, { token: 'hht_x', tokenId: null, username: 'a', role: 'user' }),
    ).resolves.toBe(true);
  });
});

describe('parseStoredLogin', () => {
  it('reads a kept login and refuses anything else', () => {
    expect(
      parseStoredLogin('{"token":"pat_1","tokenId":"tok_1","username":"a","role":"user"}'),
    ).toEqual({ token: 'pat_1', tokenId: 'tok_1', username: 'a', role: 'user' });
    expect(parseStoredLogin('{"token":"pat_1"}')).toBeNull();
    expect(parseStoredLogin('not json')).toBeNull();
    expect(parseStoredLogin(null)).toBeNull();
  });
});

describe('AuthSession', () => {
  function memoryStore() {
    const map = new Map<string, string>();
    return new StorageCredentialStore({
      get: (key) => map.get(key) ?? null,
      set: (key, value) => void map.set(key, value),
      remove: (key) => void map.delete(key),
    });
  }

  it('restores, signs in and signs out', async () => {
    const { http } = fakeHub({
      'GET /api/auth/me': authOn,
      'POST /api/auth/token': login,
      'POST /api/auth/tokens': () => ({ status: 201, body: { id: 'tok_9', token: 'pat_9' } }),
      'POST /api/auth/logout': () => ({ status: 200, body: { ok: true } }),
      'DELETE /api/auth/tokens?id=tok_9': () => ({ status: 200, body: { ok: true } }),
    });
    const store = memoryStore();
    const session = new AuthSession({ http, store, hubKey: 'http://hub:8089', kind: 'token' });

    await session.restore();
    expect(session.login).toBeNull();

    await session.signIn('avi', 'pw');
    expect(http.token).toBe('Bearer pat_9');
    expect(await store.load('http://hub:8089')).toMatchObject({ token: 'pat_9', tokenId: 'tok_9' });

    const again = new AuthSession({ http, store, hubKey: 'http://hub:8089', kind: 'token' });
    http.setToken(null);
    await again.restore();
    expect(http.token).toBe('Bearer pat_9');

    await again.signOut();
    expect(http.token).toBeNull();
    expect(await store.load('http://hub:8089')).toBeNull();
  });
});
