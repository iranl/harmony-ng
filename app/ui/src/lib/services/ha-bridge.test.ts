import { describe, expect, it } from 'vitest';
import { haBridgeStateFixture } from '../../test/fixtures/haBridge';
import { mockHubHttp } from '../../test/mock-hub-http';
import { forgetHaBridge, getHaBridge } from './ha-bridge';

describe('ha-bridge service', () => {
  it('reads the bridge status from GET /api/ha-bridge', async () => {
    const http = mockHubHttp(
      async () => haBridgeStateFixture,
      async () => null,
    );
    await expect(getHaBridge(http)).resolves.toEqual(haBridgeStateFixture);
    expect(http.get).toHaveBeenCalledWith('/api/ha-bridge');
  });

  it('posts POST /api/ha-bridge/forget and returns removed and kept', async () => {
    const reply = { ok: true, removed: 9, kept: 3 };
    const http = mockHubHttp(
      async () => null,
      async () => reply,
    );
    await expect(forgetHaBridge(http)).resolves.toEqual(reply);
    expect(http.post).toHaveBeenCalledWith('/api/ha-bridge/forget', {});
  });
});
