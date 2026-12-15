import { describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from './http';
import { getRemoteLayouts, layoutKey } from './remote-layouts';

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
});
