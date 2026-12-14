import { describe, expect, it } from 'vitest';
import { reply, scriptedHub, sent } from '../../test/scripted-hub';
import {
  createAccessToken,
  deleteAccount,
  getAccessTokens,
  getAccounts,
  revokeAccessToken,
  saveAccount,
  setSignIn,
} from './access';
import { HubError } from './http';

describe('the account and token calls', () => {
  it('read the accounts and the tokens', async () => {
    const accounts = {
      ok: true,
      auth_enabled: true,
      users: [{ username: 'admin', role: 'admin' }],
    };
    const tokens = [{ id: 'tok_1', name: 'Script', role: 'user' }];
    const { http } = scriptedHub({
      'GET /api/users': accounts,
      'GET /api/auth/tokens': { ok: true, tokens },
    });

    expect(await getAccounts(http)).toEqual(accounts);
    expect(await getAccessTokens(http)).toEqual(tokens);
  });

  it('send the changes the Hub documents', async () => {
    const { http, fetch } = scriptedHub({
      'POST /api/users': { ok: true },
      'DELETE /api/users': { ok: true },
      'POST /api/system-action': { ok: true, auth_enabled: true },
      'POST /api/auth/tokens': { ok: true, id: 'tok_2', name: 'HA', role: 'admin', token: 'pat_x' },
      'DELETE /api/auth/tokens': { ok: true },
    });

    await saveAccount(http, { username: 'bob', role: 'user', password: 'pw' });
    await deleteAccount(http, 'bob & co');
    await setSignIn(http, { enabled: true, username: 'admin', password: 'secret' });
    expect((await createAccessToken(http, 'HA', 'admin')).token).toBe('pat_x');
    await revokeAccessToken(http, 'tok_2');

    expect(sent(fetch).map(({ request, body }) => [request, body])).toEqual([
      ['POST /api/users', { username: 'bob', role: 'user', password: 'pw' }],
      ['DELETE /api/users?username=bob%20%26%20co', undefined],
      [
        'POST /api/system-action',
        { action: 'auth', authEnabled: true, authUsername: 'admin', authPassword: 'secret' },
      ],
      ['POST /api/auth/tokens', { name: 'HA', role: 'admin' }],
      ['DELETE /api/auth/tokens?id=tok_2', undefined],
    ]);
  });

  it("rejects with the Hub's reason", async () => {
    const { http } = scriptedHub({
      'POST /api/users': reply(400, { ok: false, error: 'No admin would be left' }),
    });

    const failure = saveAccount(http, { username: 'admin', role: 'user' });

    await expect(failure).rejects.toThrow(HubError);
    await expect(failure).rejects.toThrow('No admin would be left');
  });
});
