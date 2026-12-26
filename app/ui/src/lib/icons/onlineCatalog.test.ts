import { describe, expect, it, vi } from 'vitest';
import { HubHttpClient } from '../services/http';
import {
  ICON_CATALOG_FALLBACK_URL,
  ICON_CATALOG_MANIFEST_URL,
  fetchIconAssetBlob,
  listCatalogCountries,
  loadOnlineCatalog,
  searchOnlineIcons,
  type OnlineIconItem,
} from './onlineCatalog';

const sampleItems: OnlineIconItem[] = [
  {
    source: 'simple-icons',
    id: 'netflix',
    name: 'Netflix',
    url: 'https://example.com/n.svg',
    hex: 'E50914',
  },
  {
    source: 'simple-icons',
    id: 'sony',
    name: 'Sony',
    url: 'https://example.com/s.svg',
    hex: '000000',
  },
  {
    source: 'tv-logos',
    id: 'gb/bbc-one',
    name: 'BBC One',
    url: 'https://example.com/bbc1.png',
    country: 'gb',
    aliases: ['bbc1'],
  },
  {
    source: 'picons',
    id: 'hbo',
    name: 'HBO',
    url: 'https://example.com/hbo.png',
    country: 'us',
  },
];

describe('onlineCatalog', () => {
  it('ranks exact, prefix, substring and alias matches and filters by source/country', () => {
    expect(searchOnlineIcons(sampleItems, 'sony').map((i) => i.id)).toEqual(['sony']);
    expect(searchOnlineIcons(sampleItems, 'bbc1').map((i) => i.id)).toEqual(['gb/bbc-one']);
    expect(searchOnlineIcons(sampleItems, '', { source: 'tv-logos' }).map((i) => i.id)).toEqual([
      'gb/bbc-one',
    ]);
    expect(searchOnlineIcons(sampleItems, '', { source: 'brands' }).map((i) => i.id)).toEqual([
      'netflix',
      'sony',
    ]);
    expect(searchOnlineIcons(sampleItems, '', { country: 'us' }).map((i) => i.id)).toEqual(['hbo']);
    expect(listCatalogCountries(sampleItems)).toEqual(['gb', 'us']);
  });

  it('loads manifest and source indexes from the fixed Harmony-NG/icon-catalog URL', async () => {
    const fetchMock = vi.fn(async (url: string) => {
      if (url === ICON_CATALOG_MANIFEST_URL) {
        return new Response(
          JSON.stringify({
            version: '2026-12-20',
            generatedAt: '2026-12-20T00:00:00Z',
            sources: {
              'simple-icons': {
                count: 1,
                indexUrl: 'simple-icons.json',
                license: 'CC0-1.0',
                attributionUrl: 'https://simpleicons.org',
              },
              extra: {
                count: 1,
                indexUrl: 'extra.json',
                license: 'Upstream trademarks',
                attributionUrl: '',
              },
            },
          }),
          { status: 200, headers: { 'content-type': 'application/json' } },
        );
      }
      if (url.endsWith('/extra.json')) {
        return Response.json([
          { id: 'nintendo', name: 'Nintendo', url: 'https://example.com/nintendo.svg' },
        ]);
      }
      if (url.endsWith('/simple-icons.json')) {
        return new Response(
          JSON.stringify([
            { slug: 'netflix', title: 'Netflix', hex: 'E50914', url: 'https://example.com/n.svg' },
          ]),
          { status: 200, headers: { 'content-type': 'application/json' } },
        );
      }
      return new Response('missing', { status: 404 });
    });

    const result = await loadOnlineCatalog({
      forceRefresh: true,
      fetchImpl: fetchMock as typeof fetch,
    });
    expect(result.manifest.version).toBe('2026-12-20');
    expect(result.items).toEqual([
      {
        source: 'extra',
        id: 'nintendo',
        name: 'Nintendo',
        url: 'https://example.com/nintendo.svg',
        hex: undefined,
        country: undefined,
        aliases: undefined,
      },
      {
        source: 'simple-icons',
        id: 'netflix',
        name: 'Netflix',
        url: 'https://example.com/n.svg',
        hex: 'E50914',
        country: undefined,
        aliases: undefined,
      },
    ]);
  });

  it('reads the catalog from GitHub when the CDN does not answer', async () => {
    const asked: string[] = [];
    const fetchMock = vi.fn(async (url: string) => {
      asked.push(url);
      if (url === ICON_CATALOG_MANIFEST_URL) throw new TypeError('Failed to fetch');
      if (url === `${ICON_CATALOG_FALLBACK_URL}/manifest.json`) {
        return Response.json({
          version: '2026-12-24',
          generatedAt: '2026-12-24T00:00:00Z',
          sources: {
            'tv-logos': { count: 1, indexUrl: 'tv-logos.json', license: 'MIT', attributionUrl: '' },
          },
        });
      }
      if (url === `${ICON_CATALOG_FALLBACK_URL}/tv-logos.json`) {
        return Response.json([{ id: 'gb/bbc-one', name: 'BBC One', url: 'logos/bbc-one.png' }]);
      }
      return new Response('missing', { status: 404 });
    });

    const result = await loadOnlineCatalog({
      forceRefresh: true,
      fetchImpl: fetchMock as typeof fetch,
    });
    expect(asked[0]).toBe(ICON_CATALOG_MANIFEST_URL);
    expect(ICON_CATALOG_MANIFEST_URL).toMatch(/^https:\/\/cdn\.jsdelivr\.net\//);
    expect(result.items.map((item) => item.url)).toEqual([
      `${ICON_CATALOG_FALLBACK_URL}/logos/bbc-one.png`,
    ]);
  });

  it("fills an entry's id or file into the address pattern of its source", async () => {
    const source = (indexUrl: string, urlPattern: string) => ({
      count: 1,
      indexUrl,
      urlPattern,
      license: '',
      attributionUrl: '',
    });
    const fetchMock = vi.fn(async (url: string) => {
      if (url === ICON_CATALOG_MANIFEST_URL) {
        return Response.json({
          version: '2026-12-24',
          generatedAt: '2026-12-24T00:00:00Z',
          sources: {
            'tv-logos': source('tv-logos.json', 'https://tv.example.com/countries/{id}.png'),
            picons: source('picons-snp.json', 'https://picons.example.com/{file}'),
          },
        });
      }
      return url.endsWith('/tv-logos.json')
        ? Response.json([{ id: 'ukraine/100%-news-ua', name: '100% News' }])
        : Response.json([{ id: 'hbo', name: 'Hbo', file: 'hbo.default.svg' }]);
    });

    const result = await loadOnlineCatalog({
      forceRefresh: true,
      fetchImpl: fetchMock as typeof fetch,
    });
    expect(result.items.map((item) => item.url)).toEqual([
      'https://tv.example.com/countries/ukraine/100%25-news-ua.png',
      'https://picons.example.com/hbo.default.svg',
    ]);
  });

  it('leaves out a source it cannot read, does not cache that, and fails when none is left', async () => {
    const put = vi.fn();
    const db = {
      transaction: () => {
        const tx = { objectStore: () => ({ put }), oncomplete: () => {} };
        queueMicrotask(() => tx.oncomplete());
        return tx;
      },
    };
    vi.stubGlobal('indexedDB', {
      open: () => {
        const req = { result: db, onsuccess: () => {} };
        queueMicrotask(() => req.onsuccess());
        return req;
      },
    });
    const good = () =>
      Response.json([{ id: 'sony', name: 'Sony', url: 'https://example.com/s.png' }]);
    const load = (extra: () => Response, brands: () => Response) =>
      loadOnlineCatalog({
        forceRefresh: true,
        fetchImpl: (async (url: string) => {
          if (url.endsWith('/extra.json')) return extra();
          if (url.endsWith('/simple-icons.json')) return brands();
          return Response.json({
            sources: {
              extra: { indexUrl: 'extra.json' },
              'simple-icons': { indexUrl: 'simple-icons.json' },
            },
          });
        }) as typeof fetch,
      });
    const failures: Array<() => Response> = [
      () => new Response('[{"id": "a"} {"id": "b"}]'),
      () => new Response('missing', { status: 404 }),
      () => Response.json([{ id: 'a', name: 'A' }]),
      () => {
        throw new TypeError('Failed to fetch');
      },
    ];
    try {
      for (const bad of failures) {
        const { items } = await load(bad, good);
        expect(items.map((item) => item.id)).toEqual(['sony']);
        await expect(load(bad, bad)).rejects.toThrow();
      }
      expect(put).not.toHaveBeenCalled();
      await load(good, good);
      expect(put).toHaveBeenCalledTimes(1);
    } finally {
      vi.unstubAllGlobals();
    }
  });

  it('falls back to Hub proxy only when allowed and throws clear error otherwise', async () => {
    const corsFail = vi.fn(async () => {
      throw new TypeError('Failed to fetch');
    });
    const proxyFetch = vi.fn(
      async () =>
        new Response(new Uint8Array([1, 2, 3]), {
          status: 200,
          headers: { 'content-type': 'image/png' },
        }),
    );
    const http = new HubHttpClient({ fetch: proxyFetch });

    await expect(
      fetchIconAssetBlob('https://example.com/a.png', http, {
        allowProxy: false,
        fetchImpl: corsFail as typeof fetch,
      }),
    ).rejects.toThrow('CORS_BLOCKED_ADMIN_REQUIRED');

    const blob = await fetchIconAssetBlob('https://example.com/a.png', http, {
      allowProxy: true,
      fetchImpl: corsFail as typeof fetch,
    });
    expect(blob.size).toBe(3);
    expect(proxyFetch).toHaveBeenCalledTimes(1);
  });
});
