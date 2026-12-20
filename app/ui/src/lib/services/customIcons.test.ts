import { describe, expect, it, vi } from 'vitest';
import { HubHttpClient, HubError } from './http';
import {
  DEFAULT_CUSTOM_ICON_LIMITS,
  deleteCustomIcon,
  effectiveIconLimits,
  fetchIconViaProxy,
  getCustomIconLimits,
  getUsbStorageStatus,
  listCustomIcons,
  listHubIcons,
  normalizeCustomIconsResponse,
  pushIconToRemotes,
  saveCustomIconLimits,
  uploadCustomIcon,
} from './customIcons';

function jsonResponse(body: unknown, status = 200): Response {
  return new Response(JSON.stringify(body), {
    status,
    headers: { 'content-type': 'application/json' },
  });
}

describe('customIcons service', () => {
  it('lists stock and custom icons and queries USB storage', async () => {
    const fetchMock = vi.fn(async (input: string) => {
      if (input === '/api/icons') return jsonResponse(['tv.png', 'custom_demo.png']);
      if (input === '/api/custom-icons') {
        return jsonResponse({
          ok: true,
          icons: [{ filename: 'custom_demo.png', url: '/assets/custom_demo.png', size: 1200 }],
        });
      }
      if (input === '/api/usb-storage') {
        return jsonResponse({ ok: true, mode: 'usb', busy: false, message: '', free_kb: 500000 });
      }
      return jsonResponse({ error: 'unexpected' }, 404);
    });
    const http = new HubHttpClient({ fetch: fetchMock });

    expect(await listHubIcons(http)).toEqual(['tv.png', 'custom_demo.png']);
    expect((await listCustomIcons(http)).icons).toHaveLength(1);
    expect((await getUsbStorageStatus(http)).mode).toBe('usb');
  });

  it('uploads, deletes, pushes to remotes and saves USB limits', async () => {
    const calls: Array<{ input: string; init: RequestInit }> = [];
    const fetchMock = vi.fn(async (input: string, init: RequestInit) => {
      calls.push({ input, init });
      if (input === '/api/custom-icons' && init.method === 'POST') {
        return jsonResponse({ ok: true, filename: 'custom_hbo.png', url: '/x', size: 1024 });
      }
      if (input.startsWith('/api/custom-icons?filename=') && init.method === 'DELETE') {
        return jsonResponse({ ok: true, deleted: 'custom_hbo.png' });
      }
      return jsonResponse({ ok: true });
    });
    const http = new HubHttpClient({ fetch: fetchMock });

    const up = await uploadCustomIcon(http, {
      name: 'hbo',
      image_base64: 'data:image/png;base64,AA',
    });
    expect(up.filename).toBe('custom_hbo.png');

    const del = await deleteCustomIcon(http, 'custom_hbo.png');
    expect(del.deleted).toBe('custom_hbo.png');

    await pushIconToRemotes(http, 'hbo', 'activity', 1);
    expect(calls[2].input).toBe('/api/rf/push-icon?id=hbo&type=activity&slot=1');

    await saveCustomIconLimits(http, {
      max_icon_bytes: 32768,
      max_count: 256,
      max_total_bytes: 2097152,
    });
    expect(JSON.parse(String(calls[3].init.body))).toEqual({
      custom_icon_max_bytes: 32768,
      custom_icon_max_count: 256,
      custom_icon_max_total_bytes: 2097152,
    });
  });

  it('fetches proxy blob with auth header and maps 401 to unauthorized HubError', async () => {
    const onUnauthorized = vi.fn();
    const fetchMock = vi
      .fn()
      .mockResolvedValueOnce(
        new Response(new Uint8Array([137, 80, 78, 71]), {
          status: 200,
          headers: { 'content-type': 'image/png' },
        }),
      )
      .mockResolvedValueOnce(new Response('', { status: 401 }));

    const http = new HubHttpClient({ fetch: fetchMock, token: 'tok_123', onUnauthorized });
    const blob = await fetchIconViaProxy(http, 'https://example.com/logo.png');
    expect(blob.size).toBe(4);
    const firstHeaders = new Headers(fetchMock.mock.calls[0][1].headers);
    expect(firstHeaders.get('Authorization')).toBe('Bearer tok_123');
    expect(fetchMock.mock.calls[0][0]).toContain(
      '/api/custom-icons/proxy-fetch?url=https%3A%2F%2Fexample.com%2Flogo.png',
    );

    await expect(fetchIconViaProxy(http, 'https://example.com/logo.png')).rejects.toMatchObject({
      kind: 'unauthorized',
      status: 401,
    } satisfies Partial<HubError>);
    expect(onUnauthorized).toHaveBeenCalledTimes(1);
  });

  it('falls back to flash defaults when limits are absent or invalid', () => {
    expect(effectiveIconLimits(undefined)).toEqual(DEFAULT_CUSTOM_ICON_LIMITS);
    expect(
      effectiveIconLimits({ limits: { max_icon_bytes: 0, max_count: 10, max_total_bytes: 100 } }),
    ).toEqual(DEFAULT_CUSTOM_ICON_LIMITS);
    expect(
      effectiveIconLimits({
        limits: { max_icon_bytes: 32768, max_count: 256, max_total_bytes: 1048576 },
      }),
    ).toEqual({ max_icon_bytes: 32768, max_count: 256, max_total_bytes: 1048576 });
  });

  it('normalizes array GET /api/custom-icons and reads limits from /api/settings', async () => {
    expect(
      normalizeCustomIconsResponse([
        { filename: 'custom_a.png', url: '/assets/icons/custom_a.png', size: 512 },
      ]),
    ).toEqual({
      ok: true,
      icons: [{ filename: 'custom_a.png', url: '/assets/icons/custom_a.png', size: 512 }],
    });

    const http = new HubHttpClient({
      fetch: vi.fn(async () =>
        jsonResponse({
          ok: true,
          custom_icon_max_bytes: 32768,
          custom_icon_max_count: 256,
          custom_icon_max_total_bytes: 2097152,
        }),
      ),
    });
    expect(await getCustomIconLimits(http)).toEqual({
      max_icon_bytes: 32768,
      max_count: 256,
      max_total_bytes: 2097152,
    });
  });
});
