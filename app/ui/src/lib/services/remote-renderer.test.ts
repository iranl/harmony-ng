import { describe, expect, it, vi } from 'vitest';
import { loadRemoteRenderer, type RemotePreviewModule } from './remote-renderer';

function preview(): RemotePreviewModule {
  return {
    loadHubRenderer: vi.fn(async () => 'module'),
    writeRemoteConfig: vi.fn(),
    loadTheme: vi.fn(async () => true),
    remoteActivityId: (id) => id,
    render: vi.fn(),
  };
}

describe('remote-renderer', () => {
  it("imports the Hub's renderer once per Hub, at the build's versioned URL", async () => {
    const module = preview();
    const importer = vi.fn<(url: string) => Promise<RemotePreviewModule>>(async () => module);

    const first = await loadRemoteRenderer('http://hub-a', importer);
    await loadRemoteRenderer('http://hub-a', importer);

    expect(first).toEqual({ preview: module, module: 'module' });
    expect(importer).toHaveBeenCalledTimes(1);
    expect(importer.mock.calls[0]![0]).toMatch(
      /^http:\/\/hub-a\/assets\/remote_preview\.js\?v=\w+$/,
    );
    expect(module.loadHubRenderer).toHaveBeenCalledWith('http://hub-a');
  });

  it('answers null without the renderer, and tries again on the next opening', async () => {
    const importer = vi
      .fn<(url: string) => Promise<RemotePreviewModule>>()
      .mockRejectedValueOnce(new TypeError('Failed to fetch dynamically imported module'))
      .mockResolvedValueOnce(preview());

    expect(await loadRemoteRenderer('http://hub-b', importer)).toBeNull();
    expect(await loadRemoteRenderer('http://hub-b', importer)).not.toBeNull();
    expect(importer).toHaveBeenCalledTimes(2);
  });

  it('imports the renderer from the web root of the Hub that serves the app at /app/', async () => {
    const base = Object.assign(document.createElement('base'), { href: '/app/' });
    document.head.append(base);
    const importer = vi.fn<(url: string) => Promise<RemotePreviewModule>>(async () => preview());

    await loadRemoteRenderer('', importer).finally(() => base.remove());

    expect(new URL(importer.mock.calls[0]![0]).pathname).toBe('/assets/remote_preview.js');
  });
});
