import { describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from './http';
import { getRemoteLayouts, layoutKey, saveRemoteLayout } from './remote-layouts';

describe('remote layouts', () => {
  it('reads the layouts the legacy remotes saved, by activity or device', async () => {
    const stored = { ok: true, layouts: { activity_1001: { grid: [null] } } };
    const http = { get: vi.fn(async () => stored) };

    await expect(getRemoteLayouts(http as unknown as HubHttpClient)).resolves.toEqual(stored);
    expect(http.get).toHaveBeenCalledWith('/api/ui-remote-layout');
    expect([layoutKey('activity', '1001'), layoutKey('device', '7')]).toEqual([
      'activity_1001',
      'device_7',
    ]);
  });

  it('saves one layout, sending the others back as the Hub holds them', async () => {
    const stored = {
      ok: true,
      layouts: { device_7: { grid: [] }, activity_1001: { grid: [null] } },
    };
    const http = {
      get: vi.fn(async () => structuredClone(stored)),
      post: vi.fn(async () => ({ ok: true })),
    };
    const mine = { grid: [{ deviceId: '1', command: 'Mute' }] };

    await expect(
      saveRemoteLayout(http as unknown as HubHttpClient, 'activity_1001', mine),
    ).resolves.toEqual({
      ok: true,
      layouts: { device_7: { grid: [] }, activity_1001: mine },
    });
    expect(http.post).toHaveBeenCalledWith('/api/ui-remote-layout', {
      ok: true,
      layouts: { device_7: { grid: [] }, activity_1001: mine },
    });

    // None goes back to the default; a file with no layouts gets the object.
    http.get.mockResolvedValueOnce({ ok: true } as unknown as typeof stored);
    await saveRemoteLayout(http as unknown as HubHttpClient, 'activity_1001', null);
    expect(http.post).toHaveBeenLastCalledWith('/api/ui-remote-layout', { ok: true, layouts: {} });
  });

  it('sends nothing when the layout it would replace is refused', async () => {
    const mine = { grid: [] };
    const http = {
      get: vi.fn(async () => ({ layouts: { activity_1001: mine } })),
      post: vi.fn(),
    };
    const accept = vi.fn(() => false);

    await expect(
      saveRemoteLayout(http as unknown as HubHttpClient, 'activity_1001', null, accept),
    ).resolves.toBeNull();
    expect(accept).toHaveBeenCalledWith(mine);
    expect(http.post).not.toHaveBeenCalled();
  });

  it('sends nothing when the others cannot be read: the save would drop them', async () => {
    const http = { get: vi.fn(async () => Promise.reject(new Error('500'))), post: vi.fn() };

    await expect(
      saveRemoteLayout(http as unknown as HubHttpClient, 'activity_1001', { grid: [] }),
    ).rejects.toThrow('500');
    expect(http.post).not.toHaveBeenCalled();
  });
});
