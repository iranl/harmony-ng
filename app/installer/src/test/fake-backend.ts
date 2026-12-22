import { vi, type Mocked } from 'vitest';
import type { Backend, FoundHub, Output, Setup, StartOptions, StepEvent } from '../lib/backend';

export const READY: Setup = {
  script: '/bundle/tools/install_hub.py',
  python: { status: 'found', version: '3.13', bundled: false },
  stop_mode: 'graceful',
};

/** A backend whose calls are spies; `emit` plays what the installer would send. */
export type FakeBackend = Mocked<Backend> & { emit(output: Output): void };

/** Hubs as install_hub.py --discover names them: Harmony-NG first. */
export const LIVING_ROOM: FoundHub = {
  kind: 'ng',
  address: '192.0.2.10',
  name: 'Living Room',
  version: '4.1.0',
};
export const STOCK_HUB: FoundHub = {
  kind: 'stock',
  address: '192.0.2.20',
  name: 'Harmony Hub',
  version: '4.15.600',
};

export function fakeBackend(setup: Setup = READY, hubs: FoundHub[] = []): FakeBackend {
  let onOutput: ((output: Output) => void) | null = null;
  return {
    setup: vi.fn(async () => setup),
    start: vi.fn(
      async (_script: string, _options: StartOptions, handler: (output: Output) => void) => {
        onOutput = handler;
      },
    ),
    discover: vi.fn(async () => hubs),
    usbState: vi.fn(async () => false),
    answer: vi.fn(async () => {}),
    cancel: vi.fn(async () => {}),
    skipBackup: vi.fn(async () => {}),
    exportLog: vi.fn(async () => {}),
    quit: vi.fn(async () => {}),
    pickScript: vi.fn(async () => '/picked/install_hub.py'),
    pickLogPath: vi.fn(async (name: string) => `/home/user/${name}`),
    openUrl: vi.fn(async () => {}),
    onCloseRequested: vi.fn(async () => () => {}),
    emit(output) {
      if (!onOutput) throw new Error('emit before start');
      onOutput(output);
    },
  };
}

export function step(id: StepEvent['id'], status: StepEvent['status'], percent?: number): Output {
  return {
    kind: 'event',
    event: { type: 'step', id, status, message: `${id} ${status}`, percent },
  };
}

/** A step's progress while its tool runs a part a stop must not cut (a kernel write). */
export function uncutStep(id: StepEvent['id']): Output {
  return {
    kind: 'event',
    event: { type: 'step', id, status: 'progress', message: `${id} uncut`, uncut: true },
  };
}
