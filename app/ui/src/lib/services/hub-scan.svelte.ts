/**
 * The network scan of docs/UI_INVENTORY.md 17.02: every address of the local /24 subnets is
 * asked for `/health` on port 8089, a few at a time, with progress and cancel. A wrapped app that
 * finds the Hubs itself (`NativeShell.findHubs`) lists those instead. A Hub found is only listed:
 * nothing is saved until the user adds it.
 */
import { hubClient } from './app-hub';
import { HUB_PORT } from './hubUrl';
import type { HubHttpClient } from './http';
import { nativeShell } from './platform';
import { getHubStatus } from './system';
import type { HealthResponse } from './types';

export interface FoundHub {
  /** Its origin, as `HubsStore` keeps it. */
  readonly url: string;
  readonly host: string;
  /** The Hub's own name; null when it asks for a sign-in before telling it. */
  readonly name: string | null;
  readonly version?: string;
}

type ScanClient = Pick<HubHttpClient, 'get'>;

const IPV4 = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.\d{1,3}$/;

/** Asked when no address tells where the local network is: the most common home subnet. */
export const DEFAULT_SUBNET = '192.168.1';

/**
 * The /24 subnets of the given hosts (the page's, the saved Hubs'), in order, without loopback
 * or names. A browser does not tell its own address, so with none the common default is used.
 */
export function scanSubnets(hosts: readonly string[]): string[] {
  const subnets: string[] = [];
  for (const host of hosts) {
    const match = IPV4.exec(host);
    const subnet = match && match[1] !== '127' ? `${match[1]}.${match[2]}.${match[3]}` : null;
    if (subnet && !subnets.includes(subnet)) subnets.push(subnet);
  }
  return subnets.length ? subnets : [DEFAULT_SUBNET];
}

/** The Hub's `/health` answer, or null for anything that is not a Hub or does not answer. */
export async function probeHub(
  client: ScanClient,
  options: { signal?: AbortSignal; timeoutMs?: number } = {},
): Promise<HealthResponse | null> {
  try {
    const health = await client.get<HealthResponse>('/health', { ...options, auth: false });
    return health?.service === 'hub_daemon' ? health : null;
  } catch {
    return null;
  }
}

export interface HubScanOptions {
  /** A client for one address; the app's makes a plain one. */
  clientFor?: (url: string) => ScanClient;
  /** Addresses asked at the same time. */
  concurrency?: number;
  /** How long one address may take; an address with nothing on it often never answers. */
  timeoutMs?: number;
  /** Finds the Hubs instead of the subnet scan; the wrapped app's `findHubs` by default. */
  find?: ((signal: AbortSignal) => Promise<FoundHub[]>) | null;
}

export class HubScan {
  running = $state(false);
  /** Addresses asked so far, of {@link total}; both stay 0 while the wrapped app finds the Hubs. */
  checked = $state(0);
  total = $state(0);
  /** A search was started, and is under way or over. */
  started = $state(false);
  found = $state<readonly FoundHub[]>([]);
  /** The last scan was stopped before it asked every address. */
  cancelled = $state(false);
  private controller: AbortController | null = null;
  private readonly clientFor: (url: string) => ScanClient;
  private readonly concurrency: number;
  private readonly timeoutMs: number;
  private readonly find: ((signal: AbortSignal) => Promise<FoundHub[]>) | null;

  constructor(options: HubScanOptions = {}) {
    this.clientFor = options.clientFor ?? hubClient;
    this.concurrency = options.concurrency ?? 32;
    this.timeoutMs = options.timeoutMs ?? 1500;
    const shell = nativeShell();
    this.find = options.find === undefined ? (shell?.findHubs?.bind(shell) ?? null) : options.find;
  }

  /** Scans the subnets of `hosts` ({@link scanSubnets}); resolves when done or cancelled. */
  async start(hosts: readonly string[]): Promise<void> {
    if (this.running) return;
    const controller = new AbortController();
    this.controller = controller;
    this.started = true;
    if (this.find) {
      await this.findNatively(this.find, controller);
      return;
    }
    const addresses = scanSubnets(hosts).flatMap((subnet) =>
      Array.from({ length: 254 }, (_, index) => `${subnet}.${index + 1}`),
    );
    this.running = true;
    this.found = [];
    this.cancelled = false;
    this.checked = 0;
    this.total = addresses.length;

    let next = 0;
    const worker = async (): Promise<void> => {
      while (next < addresses.length && !controller.signal.aborted) {
        const host = addresses[next++];
        const hub = await this.ask(host, controller.signal);
        if (controller.signal.aborted) return;
        this.checked += 1;
        if (hub) this.found = [...this.found, hub];
      }
    };
    await Promise.all(Array.from({ length: this.concurrency }, worker));
    if (this.controller === controller) {
      this.controller = null;
      this.running = false;
    }
  }

  private async findNatively(
    find: (signal: AbortSignal) => Promise<FoundHub[]>,
    controller: AbortController,
  ): Promise<void> {
    this.running = true;
    this.found = [];
    this.cancelled = false;
    this.checked = 0;
    this.total = 0;
    const found = await find(controller.signal).catch(() => []);
    if (this.controller !== controller) return;
    this.found = found;
    this.controller = null;
    this.running = false;
  }

  /** Stops at once: the requests under way are aborted, the Hubs found so far stay listed. */
  cancel(): void {
    if (!this.controller) return;
    this.controller.abort();
    this.controller = null;
    this.running = false;
    this.cancelled = true;
  }

  private async ask(host: string, signal: AbortSignal): Promise<FoundHub | null> {
    const url = `http://${host}:${HUB_PORT}`;
    const client = this.clientFor(url);
    const health = await probeHub(client, { signal, timeoutMs: this.timeoutMs });
    if (!health) return null;
    // `/api/status` needs a sign-in on a Hub that asks for one: the Hub is listed by its address.
    const status = await getHubStatus(client, {
      signal,
      timeoutMs: this.timeoutMs,
      auth: false,
    }).catch(() => null);
    return { url, host, name: status?.hub_name || null, version: health.version };
  }
}
