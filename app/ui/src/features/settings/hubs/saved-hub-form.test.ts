import { afterEach, describe, expect, it, vi } from 'vitest';
import { HubsStore } from '../../../lib/services/hubs.svelte';
import { memoryStore } from '../../../test/memory-storage';
import { reply, scriptedHub, sent } from '../../../test/scripted-hub';
import { addressProblem, saveHubForm, testHub } from './saved-hub-form';

/** A Hub at every address, signed in with `bob`/`pw`, whose app tokens are `pat_1`, `pat_2`... */
function hubNetwork() {
  let made = 0;
  const { http, fetch } = scriptedHub({
    'GET /health': { status: 'ok', service: 'hub_daemon', version: '4.0.0' },
    'POST /api/auth/token': (init: RequestInit) =>
      (JSON.parse(String(init.body)) as { password: string }).password === 'pw'
        ? { ok: true, access_token: 'hht_s', username: 'bob', role: 'user' }
        : reply(401, { ok: false, error: 'Invalid username or password' }),
    'GET /api/auth/me': { ok: true, auth_enabled: true, authenticated: true },
    'POST /api/auth/tokens': () => {
      made += 1;
      return { ok: true, id: `tok_${made}`, name: 'n', role: 'user', token: `pat_${made}` };
    },
    'POST /api/auth/logout': { ok: true },
    'DELETE /api/auth/tokens': { ok: true },
  });
  const storage = memoryStore();
  const hubs = new HubsStore(storage);
  const urls: string[] = [];
  const reload = vi.fn(async () => {});
  const deps = {
    hubs,
    reload,
    clientFor: (url: string) => {
      urls.push(url);
      return http;
    },
  };
  return { deps, hubs, storage, fetch, urls, reload };
}

const form = (values: Partial<Record<'name' | 'address' | 'username' | 'password', string>>) => ({
  name: '',
  address: '',
  username: '',
  password: '',
  ...values,
});

describe('saveHubForm', () => {
  it('adds a Hub with an app token made from the password, which is not kept', async () => {
    const { deps, hubs, storage, urls, reload } = hubNetwork();

    const { hub, oldLoginKept } = await saveHubForm(
      form({ name: 'Den', address: '10.0.0.5', username: 'bob', password: 'pw' }),
      null,
      deps,
    );

    expect(hub).toMatchObject({ name: 'Den', url: 'http://10.0.0.5:8089' });
    expect(hubs.login(hub.id)).toEqual({ token: 'pat_1', tokenId: 'tok_1' });
    expect(urls).toEqual(['http://10.0.0.5:8089']);
    expect(oldLoginKept).toBe(false);
    expect(reload).not.toHaveBeenCalled();
    expect(JSON.stringify(storage.keys().map((key) => storage.get(key)))).not.toContain('"pw"');
  });

  it('saves nothing when the Hub refuses the login', async () => {
    const { deps, hubs } = hubNetwork();

    await expect(
      saveHubForm(form({ address: '10.0.0.5', username: 'bob', password: 'bad' }), null, deps),
    ).rejects.toMatchObject({ kind: 'unauthorized' });

    expect(hubs.hubs).toEqual([]);
  });

  it('ends the login kept for the old address when the Hub moves, and follows the active Hub', async () => {
    const { deps, hubs, fetch, reload } = hubNetwork();
    const hub = hubs.add('Den', '10.0.0.5');
    hubs.saveLogin(hub.id, { token: 'pat_old', tokenId: 'tok_old' });
    hubs.select(hub.id);

    await saveHubForm(form({ name: 'Den', address: '10.0.0.6' }), hub, deps);

    expect(sent(fetch).map(({ request, authorization }) => [request, authorization])).toEqual([
      ['DELETE /api/auth/tokens?id=tok_old', 'Bearer pat_old'],
    ]);
    expect(hubs.login(hub.id)).toBeNull();
    expect(hubs.active?.url).toBe('http://10.0.0.6:8089');
    expect(reload).toHaveBeenCalledOnce();
  });

  it('replaces the login of a Hub signed in again, and keeps it for a rename alone', async () => {
    const { deps, hubs } = hubNetwork();
    const hub = hubs.add('Den', '10.0.0.5');
    hubs.saveLogin(hub.id, { token: 'pat_old', tokenId: 'tok_old' });

    await saveHubForm(form({ name: 'Study', address: hub.url }), hub, deps);
    expect(hubs.login(hub.id)).toEqual({ token: 'pat_old', tokenId: 'tok_old' });

    await saveHubForm(
      form({ name: 'Study', address: hub.url, username: 'bob', password: 'pw' }),
      hub,
      deps,
    );
    expect(hubs.login(hub.id)).toEqual({ token: 'pat_1', tokenId: 'tok_1' });
  });
});

describe('addressProblem', () => {
  it('asks for an address that is a Hub origin and not saved as another Hub', () => {
    const saved = [{ id: 'a', name: 'A', url: 'http://10.0.0.5:8089' }];

    expect(addressProblem('', saved, null)).toBe('hubs.address_required');
    expect(addressProblem('hub/app', saved, null)).toBe('hubs.address_invalid');
    expect(addressProblem('10.0.0.5', saved, null)).toBe('hubs.address_taken');
    expect(addressProblem('10.0.0.5', saved, saved[0])).toBeNull();
  });
});

describe('testHub', () => {
  it('says whether a Hub answers, and whether it takes the login', async () => {
    const { deps } = hubNetwork();

    expect(await testHub(form({ address: '10.0.0.5' }), deps.clientFor)).toEqual({
      kind: 'found',
      version: '4.0.0',
      login: 'not-asked',
    });
    expect(
      await testHub(form({ address: '10.0.0.5', username: 'bob', password: 'pw' }), deps.clientFor),
    ).toMatchObject({ kind: 'found', login: 'accepted' });
    expect(
      await testHub(form({ address: '10.0.0.5', username: 'bob', password: 'no' }), deps.clientFor),
    ).toMatchObject({ kind: 'refused' });
  });

  it('does not sign in with a user name made of spaces', async () => {
    const { deps, fetch } = hubNetwork();

    expect(
      await testHub(form({ address: '10.0.0.5', username: '  ', password: 'pw' }), deps.clientFor),
    ).toMatchObject({ kind: 'found', login: 'not-asked' });
    expect(sent(fetch).some(({ request }) => request.includes('/api/auth/token'))).toBe(false);
  });

  it('finds no Hub where nothing answers', async () => {
    const { http } = scriptedHub({});

    expect(await testHub(form({ address: '10.0.0.9' }), () => http)).toEqual({ kind: 'no-hub' });
  });
});

describe('in a wrapped app that reaches the chosen Hubs alone', () => {
  afterEach(() => vi.unstubAllGlobals());

  it.each(['testHub', 'saveHubForm'])(
    '%s tells it the address before the first request',
    async (name) => {
      const { deps, fetch } = hubNetwork();
      const allowHub = vi.fn(async () => expect(fetch).not.toHaveBeenCalled());
      vi.stubGlobal('__HARMONY_NG_SHELL__', { allowHub });
      const values = form({ address: '10.0.0.5', username: 'bob', password: 'pw' });

      await (name === 'testHub'
        ? testHub(values, deps.clientFor)
        : saveHubForm(values, null, deps));

      expect(allowHub).toHaveBeenCalledExactlyOnceWith('http://10.0.0.5:8089');
      expect(fetch).toHaveBeenCalled();
    },
  );
});
