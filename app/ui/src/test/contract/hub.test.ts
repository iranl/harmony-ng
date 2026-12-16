// @vitest-environment node
import { describe, expect, it } from 'vitest';
import { runContractCheck } from './check';
import { breaksTheApp, formatReport } from './report';
import { SKIPPED_ROUTES } from './routes';

/**
 * The contract check against a real Hub, read-only: GETs and the WebSocket only. Opt-in, run by
 * `npm run contract:hub` with `HNG_CONTRACT_HUB=<host:port>` (and `HNG_CONTRACT_TOKEN` for a
 * Hub that asks for a sign-in); skipped everywhere else.
 */
const hub: unknown = import.meta.env.HNG_CONTRACT_HUB;
const token: unknown = import.meta.env.HNG_CONTRACT_TOKEN;
const LISTEN_MS = 5000;

describe.skipIf(typeof hub !== 'string' || !hub)('real Hub contract', () => {
  it('answers every read as the app expects', { timeout: 120_000 }, async () => {
    const address = String(hub);
    const results = await runContractCheck({
      baseUrl: /^https?:\/\//.test(address) ? address : `http://${address}`,
      token: typeof token === 'string' && token ? token : null,
      listenMs: LISTEN_MS,
    });
    console.log(formatReport(results, SKIPPED_ROUTES));
    // Fixture differences are reported, not failed: a fixture may stand for another Hub's data.
    expect(results.filter(breaksTheApp).map((r) => r.name)).toEqual([]);
  });
});
