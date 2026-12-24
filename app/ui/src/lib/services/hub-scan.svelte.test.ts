import { describe, expect, it, vi } from 'vitest';
import { HubHttpClient } from './http';
import { DEFAULT_SUBNET, HubScan, probeHub, scanSubnets } from './hub-scan.svelte';

describe('scanSubnets', () => {
  it('takes the /24 of each IPv4 host once, without loopback or names', () => {
    expect(
      scanSubnets(['192.168.4.2', 'hub.local', '127.0.0.1', '192.168.4.30', '10.0.0.7']),
    ).toEqual(['192.168.4', '10.0.0']);
  });

  it('asks the common home subnet when nothing tells the network', () => {
    expect(scanSubnets(['localhost', ''])).toEqual([DEFAULT_SUBNET]);
  });
});

/**
 * One client per address on a fetch where only `hubs` answer as Hubs; each request waits for
 * `release()` when `hold` is set, so a test sees the scan under way.
 */
function network(hubs: Record<string, { name?: string; signIn?: boolean }>, hold = false) {
  const waiting: (() => void)[] = [];
  const fetch = vi.fn(async (input: string, init: RequestInit) => {
    if (hold) await new Promise<void>((resolve) => waiting.push(resolve));
    if (init.signal?.aborted) throw new DOMException('aborted', 'AbortError');
    const url = new URL(input);
    const hub = hubs[url.hostname];
    if (!hub) throw new TypeError('Failed to fetch');
    if (url.pathname === '/health') {
      return Response.json({ status: 'ok', service: 'hub_daemon', version: '4.0.0' });
    }
    return hub.signIn
      ? Response.json({ ok: false }, { status: 401 })
      : Response.json({ ok: true, hub_name: hub.name });
  });
  const scan = new HubScan({
    clientFor: (baseUrl) => new HubHttpClient({ baseUrl, fetch }),
    concurrency: 8,
  });
  return { scan, fetch, release: () => waiting.splice(0).forEach((resolve) => resolve()) };
}

describe('HubScan', () => {
  it('lists the Hubs of the subnet with their name, or their address when they ask a sign-in', async () => {
    const { scan, fetch } = network({
      '192.168.4.20': { name: 'Living room' },
      '192.168.4.31': { signIn: true },
    });

    await scan.start(['192.168.4.2']);

    expect(scan.found).toEqual([
      {
        url: 'http://192.168.4.20:8089',
        host: '192.168.4.20',
        name: 'Living room',
        version: '4.0.0',
      },
      { url: 'http://192.168.4.31:8089', host: '192.168.4.31', name: null, version: '4.0.0' },
    ]);
    expect([scan.checked, scan.total, scan.running, scan.cancelled]).toEqual([
      254,
      254,
      false,
      false,
    ]);
    // Every address once, on port 8089, without credentials.
    const health = fetch.mock.calls.filter(([input]) => input.endsWith('/health'));
    expect(health).toHaveLength(254);
    expect(health.every(([, init]) => !new Headers(init.headers).has('Authorization'))).toBe(true);
  });

  it('cancels at once: the requests under way stop and nothing more is asked', async () => {
    const { scan, fetch, release } = network({ '192.168.4.20': {} }, true);

    const done = scan.start(['192.168.4.2']);
    expect(scan.running).toBe(true);
    expect(scan.total).toBe(254);
    scan.cancel();
    release();
    await done;

    expect([scan.running, scan.cancelled, scan.checked]).toEqual([false, true, 0]);
    expect(fetch).toHaveBeenCalledTimes(8);
  });
});

describe('probeHub', () => {
  it('is null for an address that answers but is not a Hub', async () => {
    const fetch = vi.fn(async () => Response.json({ status: 'ok', service: 'nginx' }));

    expect(await probeHub(new HubHttpClient({ baseUrl: 'http://x', fetch }))).toBeNull();
  });
});

describe('HubScan with Hubs found by the wrapped app', () => {
  const den = { url: 'http://192.168.4.20:8089', host: '192.168.4.20', name: 'Den' };

  it('lists what it finds, and asks no address itself', async () => {
    const fetch = vi.fn();
    const scan = new HubScan({
      clientFor: (baseUrl) => new HubHttpClient({ baseUrl, fetch }),
      find: async () => [den],
    });

    await scan.start(['192.168.4.2']);

    expect(scan.found).toEqual([den]);
    expect([scan.running, scan.started, scan.total]).toEqual([false, true, 0]);
    expect(fetch).not.toHaveBeenCalled();
  });

  it('lists nothing when the search fails, and nothing late after a cancel', async () => {
    const failing = new HubScan({ find: async () => Promise.reject(new Error('no network')) });
    await failing.start([]);
    expect([failing.found, failing.running]).toEqual([[], false]);

    let answer: (hubs: (typeof den)[]) => void = () => {};
    const slow = new HubScan({ find: () => new Promise((resolve) => (answer = resolve)) });
    const done = slow.start([]);
    slow.cancel();
    answer([den]);
    await done;
    expect([slow.found, slow.cancelled]).toEqual([[], true]);
  });

  it("takes the wrapped app's findHubs by default", async () => {
    vi.stubGlobal('__HARMONY_NG_SHELL__', {
      allowHub: async () => {},
      findHubs: async () => [den],
    });
    const scan = new HubScan();
    vi.unstubAllGlobals();

    await scan.start([]);
    expect(scan.found).toEqual([den]);
  });
});
