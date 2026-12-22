import { describe, expect, it } from 'vitest';
import { learnedCodeFixture } from '../../test/fixtures/ir';
import { mockHubHttp } from '../../test/mock-hub-http';
import { learnIrCode, testLearnedCode } from './ir';

describe('IR learning', () => {
  it('listens 10 s and waits longer for the Hub’s answer (docs/API.md 5.2a)', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => learnedCodeFixture,
    );
    await expect(learnIrCode(http)).resolves.toEqual(learnedCodeFixture);
    expect(http.post).toHaveBeenCalledWith('/api/capture', { timeout: 10 }, { timeoutMs: 20000 });
  });

  it('sends a learned code once through the device’s ports', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({ ok: true, port: 7 }),
    );
    await testLearnedCode(http, '3', 'F9470P1194S8B4');
    expect(http.post).toHaveBeenCalledWith('/api/ir-test-learned', {
      deviceId: '3',
      keycode: 'F9470P1194S8B4',
    });
  });
});
