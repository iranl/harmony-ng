import { describe, expect, it } from 'vitest';
import { reply, scriptedHub, sent } from '../../test/scripted-hub';
import { appTokenName, checkLogin, createAppLogin, endLogin } from './app-token';

const session = (role = 'user') => ({
  ok: true,
  access_token: 'hht_s',
  token_type: 'Bearer',
  expires_in: 86400,
  username: 'bob',
  role,
});

describe('appTokenName', () => {
  it('names the platform and the day, so an admin tells the logins apart', () => {
    const day = new Date('2026-12-13T10:00:00Z');
    const mac = 'Mozilla/5.0 (Macintosh; Intel Mac OS X 14_5) AppleWebKit/605.1.15';

    expect(appTokenName(mac, day)).toBe('Harmony-NG app (macOS, 2026-12-13)');
    expect(appTokenName('', day)).toBe('Harmony-NG app (2026-12-13)');
  });
});

describe('createAppLogin', () => {
  it('trades the password for an access token of the role, then ends the session', async () => {
    const { http, fetch } = scriptedHub({
      'POST /api/auth/token': session('user'),
      'GET /api/auth/me': { ok: true, auth_enabled: true, authenticated: true },
      'POST /api/auth/tokens': { ok: true, id: 'tok_a', name: 'n', role: 'user', token: 'pat_a' },
      'POST /api/auth/logout': { ok: true },
    });

    const login = await createAppLogin(http, 'bob', 'pw', 'Harmony-NG app (test)');

    expect(login).toEqual({ token: 'pat_a', tokenId: 'tok_a', username: 'bob', role: 'user' });
    expect(sent(fetch)).toEqual([
      {
        request: 'POST /api/auth/token',
        authorization: null,
        body: { username: 'bob', password: 'pw' },
      },
      { request: 'GET /api/auth/me', authorization: 'Bearer hht_s', body: undefined },
      {
        request: 'POST /api/auth/tokens',
        authorization: 'Bearer hht_s',
        body: { name: 'Harmony-NG app (test)', role: 'user' },
      },
      { request: 'POST /api/auth/logout', authorization: 'Bearer hht_s', body: undefined },
    ]);
  });

  it('keeps nothing when sign-in is off on the Hub', async () => {
    const { http, fetch } = scriptedHub({
      'POST /api/auth/token': session('admin'),
      'GET /api/auth/me': { ok: true, auth_enabled: false, authenticated: true },
      'POST /api/auth/logout': { ok: true },
    });

    expect(await createAppLogin(http, 'x', 'y')).toBeNull();
    expect(sent(fetch).map(({ request }) => request)).not.toContain('POST /api/auth/tokens');
  });

  it('ends the session also when the token cannot be made', async () => {
    const { http, fetch } = scriptedHub({
      'POST /api/auth/token': session(),
      'GET /api/auth/me': { ok: true, auth_enabled: true, authenticated: true },
      'POST /api/auth/tokens': reply(409, { ok: false, error: 'Too many tokens' }),
      'POST /api/auth/logout': { ok: true },
    });

    await expect(createAppLogin(http, 'bob', 'pw')).rejects.toThrow('Too many tokens');
    expect(sent(fetch).at(-1)?.request).toBe('POST /api/auth/logout');
  });

  it('rejects a wrong password as unauthorized', async () => {
    const { http } = scriptedHub({
      'POST /api/auth/token': reply(401, { ok: false, error: 'Invalid username or password' }),
    });

    await expect(createAppLogin(http, 'bob', 'bad')).rejects.toMatchObject({
      kind: 'unauthorized',
    });
  });
});

describe('endLogin', () => {
  it('deletes an access token with itself, and logs a session out', async () => {
    const { http, fetch } = scriptedHub({
      'DELETE /api/auth/tokens': { ok: true },
      'POST /api/auth/logout': { ok: true },
    });

    expect(await endLogin(http, { token: 'pat_a', tokenId: 'tok_a' })).toBe(true);
    expect(await endLogin(http, { token: 'hht_s', tokenId: null })).toBe(true);

    expect(sent(fetch).map(({ request, authorization }) => [request, authorization])).toEqual([
      ['DELETE /api/auth/tokens?id=tok_a', 'Bearer pat_a'],
      ['POST /api/auth/logout', 'Bearer hht_s'],
    ]);
  });

  it.each([
    ['gone already', reply(404, { ok: false }), true],
    ['refused as unknown', reply(401, { ok: false }), true],
    ['refused', reply(503, { ok: false }), false],
  ])('tells whether the token is gone when the Hub answers %s', async (_case, answer, gone) => {
    const { http } = scriptedHub({ 'DELETE /api/auth/tokens': () => answer });

    expect(await endLogin(http, { token: 'pat_a', tokenId: 'tok_a' })).toBe(gone);
  });

  it('is false when the Hub cannot be reached', async () => {
    const { http } = scriptedHub({});

    expect(await endLogin(http, { token: 'pat_a', tokenId: 'tok_a' })).toBe(false);
  });
});

describe('checkLogin', () => {
  it('signs in and out again, keeping nothing', async () => {
    const { http, fetch } = scriptedHub({
      'POST /api/auth/token': session(),
      'POST /api/auth/logout': { ok: true },
    });

    await checkLogin(http, 'bob', 'pw');

    expect(sent(fetch).map(({ request }) => request)).toEqual([
      'POST /api/auth/token',
      'POST /api/auth/logout',
    ]);
  });
});
