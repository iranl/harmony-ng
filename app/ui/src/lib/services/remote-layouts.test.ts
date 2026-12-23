import { describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from './http';
import {
  changeRemoteLayouts,
  getRemoteLayouts,
  layoutKey,
  LAYOUTS_LIMIT,
  LayoutsTooLargeError,
} from './remote-layouts';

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

  /** A Hub that holds these layouts. */
  const hub = (stored: object) => {
    const http = {
      get: vi.fn(async () => structuredClone(stored)),
      post: vi.fn(async () => ({ ok: true })),
    };
    return { ...http, http: http as unknown as HubHttpClient };
  };
  const mine = { grid: [{ deviceId: '1', command: 'Mute' }] };

  it('saves the layouts changed, sending the others back as the Hub holds them', async () => {
    const stored = { ok: true, layouts: { device_7: { grid: [] }, activity_1: { grid: [null] } } };
    const { http, post } = hub(stored);
    const next = { ...stored.layouts, activity_1: mine };

    await expect(
      changeRemoteLayouts(http, (layouts) => ({ ...layouts, activity_1: mine })),
    ).resolves.toEqual(next);
    expect(post).toHaveBeenCalledWith('/api/ui-remote-layout', { ok: true, layouts: next });
  });

  it('sends nothing when the change is refused', async () => {
    const { http, post } = hub({ ok: true });
    const change = vi.fn(() => null);

    await expect(changeRemoteLayouts(http, change)).resolves.toBeNull();
    expect(change).toHaveBeenCalledWith({});
    expect(post).not.toHaveBeenCalled();
  });

  it('sends nothing the Hub could not store: 256 KB, counted in bytes', async () => {
    const { http, post } = hub({ layouts: {} });
    const label = 'é'.repeat(LAYOUTS_LIMIT / 2);

    await expect(
      changeRemoteLayouts(http, () => ({ activity_1: { grid: [{ ...mine.grid[0]!, label }] } })),
    ).rejects.toBeInstanceOf(LayoutsTooLargeError);
    expect(post).not.toHaveBeenCalled();
  });

  it('sends nothing when the others cannot be read: the save would drop them', async () => {
    const { http, get, post } = hub({});
    get.mockRejectedValueOnce(new Error('500'));

    await expect(changeRemoteLayouts(http, (layouts) => layouts)).rejects.toThrow('500');
    expect(post).not.toHaveBeenCalled();
  });
});
