import { describe, expect, it, vi } from 'vitest';
import { mockHubHttp } from '../../test/mock-hub-http';
import {
  disabledPlugin,
  marketplaceFixture,
  runningPlugin,
  stoppedPlugin,
  cataloguePlugin,
} from '../../test/fixtures/plugins';
import { HubError } from './http';
import {
  bytesToBase64,
  changeRepository,
  compareVersions,
  getMarketplace,
  installArchive,
  installDevUrl,
  installFromMarketplace,
  isPluginArchiveName,
  isPluginUrl,
  marketplaceOffer,
  pairPlugin,
  pluginAction,
  pluginCatalogue,
  pluginDefaultCommands,
  pluginPairing,
  pluginState,
  pullPlugin,
  uninstallPlugin,
} from './plugins';

type Get = (path: string) => Promise<unknown>;
type Post = (path: string, body: Record<string, unknown>) => Promise<unknown>;

const [tvEntry, receiverEntry, futureEntry, wakeEntry] = marketplaceFixture;

describe('plugin requests', () => {
  it('sends the lifecycle routes of payload/source/http_api_plugins.c', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async () => ({
        ok: true,
        repositories: ['https://example.com/a.json'],
      }),
    );
    await pluginAction(http, 'demo-tv', 'stop');
    await uninstallPlugin(http, 'demo-tv');
    await pullPlugin(http, 'demo-tv');
    await installDevUrl(http, 'https://example.com/raw/demo');
    expect(await changeRepository(http, 'add', 'https://example.com/a.json')).toEqual([
      'https://example.com/a.json',
    ]);
    expect(http.post.mock.calls.map((call) => call.slice(0, 2))).toEqual([
      ['/api/plugins/action', { id: 'demo-tv', action: 'stop' }],
      ['/api/plugins/uninstall', { id: 'demo-tv' }],
      ['/api/plugins/pull', { id: 'demo-tv' }],
      ['/api/plugins/install', { url: 'https://example.com/raw/demo', dev: true }],
      ['/api/plugins/repositories', { action: 'add', url: 'https://example.com/a.json' }],
    ]);
  });

  it('asks the Hub for a fresh catalog only on refresh, and drops malformed entries', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({ ok: true, marketplace: [tvEntry, null, { name: 'no id' }] }),
      async () => ({}),
    );
    expect(await getMarketplace(http)).toEqual([tvEntry]);
    await getMarketplace(http, true);
    expect(http.get.mock.calls.map((call) => call[0])).toEqual([
      '/api/plugins/marketplace',
      '/api/plugins/marketplace?refresh=1',
    ]);
  });

  it('uploads an archive as a dev install, or with the catalog checksum', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async () => ({ ok: true }),
    );
    await installArchive(http, new Uint8Array([1, 2, 3]));
    await installArchive(http, new Uint8Array([1, 2, 3]), 'f'.repeat(64));
    expect(http.post.mock.calls.map((call) => call[1])).toEqual([
      { archive_base64: 'AQID', dev: true },
      { archive_base64: 'AQID', sha256: 'f'.repeat(64) },
    ]);
  });

  it('turns a refused pairing step into the plugin status', async () => {
    const status = { ok: false, stage: 'error', message: 'Wrong PIN' };
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async () => {
        throw new HubError('http', 'Wrong PIN', { status: 400, data: status });
      },
    );
    expect(await pairPlugin(http, 'demo-tv', { action: 'pin', pin: '1234' })).toEqual(status);
    expect(http.post.mock.calls[0]?.[1]).toEqual({ id: 'demo-tv', action: 'pin', pin: '1234' });
  });
});

describe('installFromMarketplace', () => {
  const archive = new Uint8Array([104, 110, 103]);
  const browser = () => vi.fn(async () => new Response(archive));

  it('lets the Hub download the archive with its checksum', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async () => ({ ok: true }),
    );
    const download = browser();
    expect(await installFromMarketplace(http, tvEntry, download)).toBe('hub');
    expect(http.post.mock.calls[0]?.[1]).toEqual({
      url: tvEntry.download_url,
      sha256: tvEntry.sha256,
    });
    expect(download).not.toHaveBeenCalled();
  });

  it('downloads in the browser when the Hub cannot reach the host (502)', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async (_path, body) => {
        if ('url' in body) throw new HubError('http', 'Download failed', { status: 502 });
        return { ok: true };
      },
    );
    const download = browser();
    expect(await installFromMarketplace(http, tvEntry, download)).toBe('browser');
    expect(download).toHaveBeenCalledWith(tvEntry.download_url);
    expect(http.post.mock.calls[1]?.[1]).toEqual({
      archive_base64: bytesToBase64(archive),
      sha256: tvEntry.sha256,
    });
  });

  it('never retries a refusal, or an entry without a checksum, from the browser', async () => {
    for (const [status, entry] of [
      [400, tvEntry],
      [502, { download_url: tvEntry.download_url }],
    ] as const) {
      const http = mockHubHttp<Get, Post>(
        async () => ({}),
        async () => {
          throw new HubError('http', 'refused', { status });
        },
      );
      const download = browser();
      await expect(installFromMarketplace(http, entry, download)).rejects.toThrow('refused');
      expect(download).not.toHaveBeenCalled();
    }
  });

  it('reports a browser download that fails too', async () => {
    const http = mockHubHttp<Get, Post>(
      async () => ({}),
      async () => {
        throw new HubError('http', 'Download failed', { status: 502 });
      },
    );
    const download = vi.fn(async () => new Response(null, { status: 404 }));
    await expect(installFromMarketplace(http, tvEntry, download)).rejects.toThrow('HTTP 404');
    expect(http.post).toHaveBeenCalledTimes(1);
  });
});

describe('plugin rules', () => {
  it('compares dotted versions part by part', () => {
    expect(compareVersions('1.10.0', '1.9.2')).toBe(1);
    expect(compareVersions('v2.0', '2.0.0')).toBe(0);
    expect(compareVersions('1.2.0', '1.3.0')).toBe(-1);
  });

  it('offers install, update, installed, or the version an entry needs', () => {
    expect(marketplaceOffer(tvEntry, runningPlugin)).toEqual({ kind: 'update', version: '1.3.0' });
    expect(marketplaceOffer(receiverEntry, undefined)).toEqual({ kind: 'install' });
    expect(marketplaceOffer(wakeEntry, stoppedPlugin)).toEqual({ kind: 'installed' });
    expect(marketplaceOffer(futureEntry, undefined)).toEqual({
      kind: 'incompatible',
      version: '9.0.0',
      reason: 'needs Harmony-NG 9.0.0',
    });
    // An older catalog release is no update; the same release built for this Hub is one.
    expect(marketplaceOffer({ ...tvEntry, version: '1.0.0' }, runningPlugin)).toEqual({
      kind: 'installed',
    });
    expect(marketplaceOffer({ ...wakeEntry }, { ...stoppedPlugin, compatible: false })).toEqual({
      kind: 'update',
      version: '0.9.0',
    });
  });

  it('names the state of each installed plugin', () => {
    expect(pluginState(runningPlugin)).toBe('running');
    expect(pluginState(stoppedPlugin)).toBe('stopped');
    expect(pluginState({ ...stoppedPlugin, enabled: false })).toBe('disabled');
    const onDemand = { ...stoppedPlugin, on_demand: true };
    expect(pluginState(onDemand)).toBe('on_demand');
    expect(pluginState({ ...onDemand, running: true })).toBe('running');
    expect(pluginState({ ...onDemand, enabled: false })).toBe('disabled');
    expect(pluginState(disabledPlugin)).toBe('incompatible');
  });

  it('reads the pairing only of a plugin that supports it', () => {
    expect(pluginPairing(runningPlugin)?.pin_length).toBe(4);
    expect(pluginPairing(stoppedPlugin)).toBeNull();
    expect(
      pluginPairing({ ...stoppedPlugin, manifest: { pairing: { supported: false } } }),
    ).toBeNull();
  });

  it('accepts .tar.gz and .tgz archives only', () => {
    expect(isPluginArchiveName('demo.tar.gz')).toBe(true);
    expect(isPluginArchiveName('demo.TGZ')).toBe(true);
    expect(isPluginArchiveName('demo.zip')).toBe(false);
  });

  it('takes the addresses the Hub takes', () => {
    expect(isPluginUrl('https://example.com/a/repository.json')).toBe(true);
    expect(isPluginUrl('ftp://example.com/a.json')).toBe(false);
    expect(isPluginUrl('https://example.com/a b.json')).toBe(false);
    expect(isPluginUrl('https://example.com/"a".json')).toBe(false);
  });

  it('encodes a large archive without overflowing the stack', () => {
    const bytes = new Uint8Array(300_000).fill(65);
    expect(atob(bytesToBase64(bytes))).toHaveLength(300_000);
  });
});

describe('pluginDefaultCommands', () => {
  it('gives each default command its code, range and infrared fallback', () => {
    const commands = pluginDefaultCommands('demo-tv', {
      device_type: 'demotv',
      default_commands: [
        { name: 'PowerOn' },
        { name: 'Volume', keyCode: 'PLUGIN:demo-tv:vol', range: [0, 100] },
        { name: 'Input', irKeyCode: '0000 006d', irWhen: 'use_ir' },
        { name: '' },
      ],
    });

    expect(commands).toEqual([
      { name: 'PowerOn', keyCode: 'PLUGIN:demo-tv:PowerOn', raw: 'PLUGIN:demo-tv:PowerOn' },
      { name: 'Volume', keyCode: 'PLUGIN:demo-tv:vol', raw: 'PLUGIN:demo-tv:vol', range: [0, 100] },
      {
        name: 'Input',
        keyCode: 'PLUGIN:demo-tv:Input',
        raw: 'PLUGIN:demo-tv:Input',
        irKeyCode: '0000 006d',
        irWhen: 'use_ir',
      },
    ]);
    expect(pluginDefaultCommands('demo-tv', undefined)).toEqual([]);
  });
});

describe('pluginCatalogue', () => {
  it('lists the default commands, then the optional ones, a name given twice once', () => {
    expect(pluginCatalogue('samsung-tv', cataloguePlugin.device_definition)).toEqual([
      { name: 'Home', keyCode: 'PLUGIN:samsung-tv:KEY_HOME', raw: 'PLUGIN:samsung-tv:KEY_HOME' },
      {
        name: 'HDMI 2',
        keyCode: 'PLUGIN:samsung-tv:KEY_HDMI2',
        raw: 'PLUGIN:samsung-tv:KEY_HDMI2',
        irKeyCode: 'G:GoVideoO1 32 Bit:()(0xE0E07D82)():3',
        irWhen: 'hdmi_via_ir',
      },
      {
        name: 'Volume',
        keyCode: 'PLUGIN:samsung-tv:SET_VOLUME',
        raw: 'PLUGIN:samsung-tv:SET_VOLUME',
        range: [0, 100],
      },
    ]);
    expect(pluginCatalogue('demo-tv', undefined)).toEqual([]);
  });
});
