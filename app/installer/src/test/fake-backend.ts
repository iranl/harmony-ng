import { vi, type Mocked } from 'vitest';
import type { Backend, Output, Setup, StartOptions, StepEvent } from '../lib/backend';

export const READY: Setup = {
  script: '/bundle/tools/install_hub.py',
  python: { status: 'found', version: '3.13', bundled: false },
  stop_mode: 'graceful',
};

/** A backend whose calls are spies; `emit` plays what the installer would send. */
export type FakeBackend = Mocked<Backend> & { emit(output: Output): void };

export function fakeBackend(setup: Setup = READY): FakeBackend {
  let onOutput: ((output: Output) => void) | null = null;
  return {
    setup: vi.fn(async () => setup),
    start: vi.fn(
      async (_script: string, _options: StartOptions, handler: (output: Output) => void) => {
        onOutput = handler;
      },
    ),
    answer: vi.fn(async () => {}),
    cancel: vi.fn(async () => {}),
    exportLog: vi.fn(async () => {}),
    quit: vi.fn(async () => {}),
    pickScript: vi.fn(async () => '/picked/install_hub.py'),
    pickLogPath: vi.fn(async (name: string) => `/home/user/${name}`),
    openUrl: vi.fn(async () => {}),
    openRemoteTool: vi.fn(async () => ({ kind: 'terminal' as const })),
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
