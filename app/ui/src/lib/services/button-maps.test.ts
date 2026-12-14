import { describe, expect, it, vi } from 'vitest';
import { getButtonMap, saveButtonMap } from './button-maps';
import type { HubHttpClient } from './http';

function fakeHttp(answer: unknown) {
  const http = { get: vi.fn(async () => answer), post: vi.fn(async () => ({ ok: true })) };
  return http as typeof http & Pick<HubHttpClient, 'get' | 'post'>;
}

describe('button maps', () => {
  it('reads and saves an RF slot map and the B25 map at their routes', async () => {
    const http = fakeHttp(null);
    const empty = { activities: {}, devices: {}, layers: {} };

    expect(await getButtonMap(http, '2')).toEqual(empty);
    expect(await getButtonMap(http, 'b25')).toEqual(empty);
    await saveButtonMap(http, '2', empty);
    await saveButtonMap(http, 'B25', empty);

    expect(http.get.mock.calls).toEqual([['/api/rf-mapping?slot=2'], ['/api/remote-mapping']]);
    expect(http.post.mock.calls).toEqual([
      ['/api/rf-mapping-save?slot=2', empty],
      ['/api/remote-mapping-save', empty],
    ]);
  });

  it('keeps what else a stored map holds', async () => {
    const remote = { name: 'Homatics B25', bdaddr: '' };
    expect(await getButtonMap(fakeHttp({ ok: true, remote }), 'b25')).toMatchObject({ remote });
  });
});
