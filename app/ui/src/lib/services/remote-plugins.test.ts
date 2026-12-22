import { describe, expect, it } from 'vitest';
import { mockHubHttp } from '../../test/mock-hub-http';
import { HubError } from './http';
import {
  getRemoteCatalog,
  getRemotePlugins,
  installRemoteArchive,
  installRemoteCatalogEntry,
  progressPercent,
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
