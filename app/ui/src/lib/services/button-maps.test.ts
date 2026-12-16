import { describe, expect, it } from 'vitest';
import { mockHubHttp } from '../../test/mock-hub-http';
import { copySlot, getButtonMap, saveButtonMap } from './button-maps';

const ok = async () => ({ ok: true });

describe('button maps', () => {
  it('reads and saves a slot map at its routes', async () => {
    const http = mockHubHttp(async () => ({ activities: { '1': {} } }), ok);
    const map = await getButtonMap(http, 2);
    await saveButtonMap(http, 2, map);

    expect(map).toEqual({ activities: { '1': {} }, devices: {}, layers: {} });
    expect(http.get.mock.calls).toEqual([['/api/rf-mapping?slot=2']]);
    expect(http.post.mock.calls).toEqual([['/api/rf-mapping-save?slot=2', map]]);
  });

  it("starts an empty map from the Hub's answer for a slot without one", async () => {
    const http = mockHubHttp(async () => ({ ok: true, mappings: [] }), ok);
    expect(await getButtonMap(http, 4)).toEqual({ activities: {}, devices: {}, layers: {} });
  });

  it('keeps what else a stored map holds', async () => {
    const http = mockHubHttp(async () => ({ version: 3, activities: {} }), ok);
    expect(await getButtonMap(http, 1)).toMatchObject({ version: 3 });
  });

  it('moves the activities of an older map, without an "activities" object, into one', async () => {
    const older = {
      version: 2,
      '-1': { VolumeUp: { deviceId: '1', command: 'VolumeUp' } },
      '2': { Guide: { deviceId: '3', command: 'Guide' } },
      devices: { '3': {} },
      layers: { tv: {} },
    };
    const http = mockHubHttp(async () => older, ok);

    expect(await getButtonMap(http, 1)).toEqual({
      version: 2,
      activities: { '-1': older['-1'], '2': older['2'] },
      devices: { '3': {} },
      layers: { tv: {} },
    });
  });

  it('leaves top-level entries beside an "activities" object, even an empty one, as the Hub does', async () => {
    const stored = { activities: {}, '2': { Guide: { deviceId: '3', command: 'Guide' } } };
    const http = mockHubHttp(async () => stored, ok);

    expect(await getButtonMap(http, 1)).toEqual({ ...stored, devices: {}, layers: {} });
  });

  it('copies a slot to another with what to copy', async () => {
    const http = mockHubHttp(ok, async () => ({ ok: true, copiedSettings: false }));
    const copy = { copyMappings: true, copySettings: true, targetHasScreen: false };

    expect(await copySlot(http, 1, 3, copy)).toEqual({ ok: true, copiedSettings: false });
    expect(http.post.mock.calls).toEqual([['/api/rf-mapping-copy?from=1&to=3', copy]]);
  });
});
