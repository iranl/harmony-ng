import { describe, expect, it, vi } from 'vitest';
import { LocalStorageStore } from '../services/storage';
import { WindowsAccounts, retirePlaintextLogins, type Profile } from './windows-accounts';
import { normalizeHubOrigin } from './shell';
import { AuthSession } from '../services/auth.svelte';
import { HubHttpClient } from '../services/http';
import { noFallback } from './windows-accounts';

const addr = 'http://192.168.1.88:8089';
const other = 'http://192.168.1.89:8089';
const selected = (saved: Profile[] = []) => ({
  epoch: 1,
  origin: addr,
  name: 'Test Hub',
  canRemember: true,
  autoFill: 'https://harmony-ng.downwithmusk.ca/',
  warning: 'HTTP',
  saved,
});
const profile = {
  id: 'id-1',
  address: '192.168.1.88',
  username: 'admin',
  role: 'admin',
  name: 'Test Hub',
  label: 'app',
};
const login = {
  username: 'admin',
  role: 'admin',
  remembered: true,
  token: 'native-1-1',
  tokenId: null,
};
type Action = {
  kind: string;
  marker?: string;
  origin?: string;
  password?: string;
  remember?: boolean;
};
function adapter(run: (action: Action) => unknown) {
  return new WindowsAccounts(async <T>(command: string, params?: Record<string, unknown>) => {
    expect(command).toBe('windows_account');
    return (await run(params?.action as Action)) as T;
  });
}
describe('Windows native Hub accounts', () => {
  it('does not convert the AutoFill label, embedded credentials or routes to endpoints', () => {
    for (const value of [
      'https://harmony-ng.downwithmusk.ca/',
      'HARMONY-NG.downwithmusk.ca.:8089',
      'http://name:pass@hub.local:8089',
      'https://hub.test/?credential=test',
      'hub.local/api',
    ])
      expect(normalizeHubOrigin(value)).toBeNull();
    expect(normalizeHubOrigin('https://alias.example:8443/')).toBe('https://alias.example:8443');
    expect(normalizeHubOrigin('hub.example:80')).toBe('http://hub.example:80');
  });
  it('retires only obsolete plaintext shell logins and refuses a new fallback', async () => {
    const storage = new LocalStorageStore(localStorage, 'windows-fixture.');
    storage.set('auth.' + addr, 'legacy fixture');
    storage.set('theme', 'dark');
    storage.set('auth.self', 'web fixture');
    const read = vi.spyOn(storage, 'get');
    retirePlaintextLogins(storage);
    expect(read).not.toHaveBeenCalled();
    expect(storage.get('auth.' + addr)).toBeNull();
    expect(storage.get('auth.self')).toBe('web fixture');
    expect(storage.get('theme')).toBe('dark');
    await expect(noFallback.save(addr, login)).rejects.toThrow();
    storage.clear();
  });
  it('restores a unique profile after restart and revokes only the selected login', async () => {
    const calls: Action[] = [];
    const windows = adapter((action) => {
      calls.push(action);
      if (action.kind === 'select') return selected([profile]);
      if (action.kind === 'restore') return login;
    });
    const http = new HubHttpClient({ baseUrl: addr });
    const auth = new AuthSession({ windows, http, store: noFallback, hubKey: addr, kind: 'token' });
    await windows.select(addr);
    await auth.restore();
    expect(http.token).toBe('Bearer native-1-1');
    await auth.signOut();
    expect(http.token).toBeNull();
    expect(calls.map((c) => c.kind)).toEqual(['select', 'restore', 'signOut']);
    expect(calls[2].marker).toBe('native-1-1');
    expect(calls.some((c) => c.password !== undefined)).toBe(false);
  });
  it('requires a choice with two accounts and leaves a rejected login usable', async () => {
    let failed = false;
    const calls: Action[] = [];
    const windows = adapter((action) => {
      calls.push(action);
      if (action.kind === 'select')
        return selected([profile, { ...profile, username: 'operator', id: 'id-2' }]);
      if (!failed) {
        failed = true;
        throw new Error('private diagnostic');
      }
      return login;
    });
    await windows.select(addr);
    expect(await windows.restore()).toBeNull();
    expect(calls).toHaveLength(1);
    await expect(windows.login('admin', 'test value', 'once')).rejects.toThrow(/Could not verify/);
    expect(await windows.login('admin', 'test value', 'remember')).toEqual(login);
    expect(calls.map((c) => c.remember)).toEqual([undefined, false, true]);
  });
  it('rejects a late selection after changing Hubs and refuses cross-origin sends', async () => {
    let finish: (value: typeof login) => void = () => {};
    const windows = adapter((action) =>
      action.kind === 'select'
        ? { ...selected(), origin: action.origin }
        : new Promise<typeof login>((resolve) => (finish = resolve)),
    );
    await windows.select(addr);
    const pending = windows.login('admin', 'test value', 'once');
    await windows.select(other);
    finish(login);
    await expect(pending).rejects.toThrow();
    await expect(windows.fetch(addr + '/api/status', {})).rejects.toThrow();
    await expect(
      windows.fetch(other + '/api/status', { headers: { Authorization: 'Bearer invalid' } }),
    ).rejects.toThrow();
  });
  it('expired access needs a new login and no password is saved to retry', async () => {
    const windows = adapter((action) => {
      if (action.kind === 'select') return selected([profile]);
      if (action.kind === 'restore') throw { prompt: 'Sign in again.' };
      return login;
    });
    await windows.select(addr);
    expect(await windows.restore()).toBeNull();
    expect(windows.selected?.saved).toEqual([]);
    expect(windows.notice).toMatch(/Sign in again/);
    await windows.login('admin', 'test value', 'once');
    expect(windows.notice).toBeNull();
  });
  it('discards a late rejection after a new sign-in, without replaying a command', async () => {
    let rejectOld: () => void = () => {};
    const calls: string[] = [];
    const windows = adapter((action) => {
      calls.push(action.kind);
      if (action.kind === 'select') return selected([profile]);
      if (action.kind === 'http')
        return new Promise((resolve) => {
          rejectOld = () => resolve({ status: 401, body: '{}' });
        });
      return login;
    });
    await windows.select(addr);
    await windows.restore();
    const stale = windows.fetch(addr + '/api/status', {
      headers: { Authorization: 'Bearer native-1-1' },
    });
    await windows.login('admin', 'test value', 'once');
    rejectOld();
    await expect(stale).rejects.toThrow(/selection changed/);
    expect(windows.notice).toBeNull();
    expect(windows.selected?.saved).toHaveLength(1);
    expect(calls).toEqual(['select', 'restore', 'http', 'signIn']);
  });
  it('moves the WebSocket grant into a header and never opens a second origin', async () => {
    const windows = adapter((action) => (action.kind === 'select' ? selected() : 'fixture-only'));
    const connect = vi.fn().mockResolvedValue({});
    const plugin = { connect } as unknown as Parameters<WindowsAccounts['socket']>[1];
    await windows.select(addr);
    await windows.socket('ws://192.168.1.88:8089/ws?token=native-1-1', plugin);
    expect(connect).toHaveBeenCalledWith('ws://192.168.1.88:8089/ws', {
      headers: { Authorization: 'Bearer fixture-only' },
    });
    await expect(
      windows.socket('ws://192.168.1.89:8089/ws?token=native-1-1', plugin),
    ).rejects.toThrow();
    expect(connect).toHaveBeenCalledTimes(1);
  });
});
