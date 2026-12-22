import { describe, expect, it } from 'vitest';
import { mockHubHttp } from '../../test/mock-hub-http';
import { HubError } from './http';
import {
  getRemoteCatalog,
  getRemotePlugins,
  installRemoteArchive,
  installRemoteCatalogEntry,
  progressPercent,
  remotePluginRoomKb,
  remotePluginTooLarge,
  removeRemotePlugin,
  setRemoteTheme,
} from './remote-plugins';

type Get = (path: string) => Promise<unknown>;
type Post = (path: string, body: Record<string, unknown>) => Promise<unknown>;

describe('remote plugin requests', () => {
  it('sends the routes of payload/source/http_api_remote_plugins.c', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({ ok: true, plugins: [] }),
      async () => ({ ok: true }),
    );
    await getRemotePlugins(http, 2, true);
    await setRemoteTheme(http, 2, 'neon', 'night');
    await removeRemotePlugin(http, 2, 'neon');
    expect(http.get.mock.calls[0]?.[0]).toBe('/api/remote-plugins?slot=2&live=1');
    expect(http.post.mock.calls[0]?.slice(0, 2)).toEqual([
      '/api/remote-plugins/theme',
      { slot: 2, id: 'neon', for: 'night' },
    ]);
    expect(http.post.mock.calls[1]?.slice(0, 2)).toEqual([
      '/api/remote-plugins/remove',
      { slot: 2, id: 'neon' },
    ]);
  });

  it('sends a local package as a dev install', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async () => ({ ok: true, status: 'started' }),
    );
    await installRemoteArchive(http, 1, new Uint8Array([1, 2, 3]));
    expect(http.post.mock.calls[0]?.[1]).toEqual({
      slot: 1,
      archive_base64: 'AQID',
      dev: true,
      accept_permissions: false,
    });
  });

  it('returns the permissions an app asks for instead of failing', async () => {
    const asked = {
      ok: false,
      status: 'needs_acceptance',
      id: 'snake',
      permissions: ['devices.read'],
      sensitive: [],
    };
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async () => {
        throw new HubError('http', 'accept', { status: 409, data: asked });
      },
    );
    expect(await installRemoteCatalogEntry(http, 1, 'snake')).toEqual(asked);
  });

  it('keeps other refusals as errors', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async () => {
        throw new HubError('http', 'busy', { status: 409, data: { ok: false, error: 'busy' } });
      },
    );
    await expect(installRemoteCatalogEntry(http, 1, 'neon')).rejects.toThrow('busy');
  });

  it('drops malformed catalog entries', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({
        ok: true,
        plugins: [{ id: 'neon', type: 'theme' }, { id: 'x', type: 'skin' }, null, { type: 'app' }],
      }),
      async () => ({}),
    );
    const reply = await getRemoteCatalog(http);
    expect(reply.plugins.map((p) => p.id)).toEqual(['neon']);
  });

  it('computes the transfer percentage', () => {
    expect(progressPercent(null)).toBe(0);
    expect(progressPercent({ ok: true, state: 'sending', total_bytes: 200, sent_bytes: 50 })).toBe(
      25,
    );
    expect(progressPercent({ ok: true, state: 'sending', total_bytes: 200, sent_bytes: 400 })).toBe(
      100,
    );
  });
});

describe('room on the remote', () => {
  const space = {
    data_free_kb: 10_240,
    data_keep_kb: 4096,
    tmp_free_kb: 20_480,
    tmp_need_kb: 5120,
  };

  it('is the free space less what an install keeps free', () => {
    expect(remotePluginRoomKb(space)).toBe(6144);
    expect(remotePluginRoomKb({ ...space, data_free_kb: 1000 })).toBe(0);
  });

  it('is unknown without a report (older remote firmware)', () => {
    expect(remotePluginRoomKb(undefined)).toBeNull();
    expect(remotePluginRoomKb({ ...space, data_free_kb: 0 })).toBeNull();
    expect(remotePluginTooLarge(undefined, 900 * 1024)).toBe(false);
  });

  it('refuses only a package that surely does not fit', () => {
    expect(remotePluginTooLarge(space, 6144 * 1024)).toBe(false);
    expect(remotePluginTooLarge(space, 6145 * 1024)).toBe(true);
    expect(remotePluginTooLarge(space, undefined)).toBe(false);
    // /tmp holds the package and what unpacking it needs
    expect(remotePluginTooLarge({ ...space, tmp_free_kb: 5600 }, 600 * 1024)).toBe(true);
  });
});
