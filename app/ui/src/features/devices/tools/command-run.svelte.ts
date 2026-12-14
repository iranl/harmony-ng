import { appHubHttp } from '../../../lib/services/app-hub';
import { isMacro } from '../../../lib/services/commands';
import { commandOf, sendDeviceCommand } from '../../../lib/services/devices';
import { HubError, type HubHttpClient } from '../../../lib/services/http';
import type { Device, DeviceCommand } from '../../../lib/services/types';
import { errorMessage } from '../../../lib/util/errors';

/** The gap between two commands: the IR lab of `frontend/` used 800 ms, up to 10 s. */
export const DEFAULT_GAP_MS = 800;
export const MAX_GAP_MS = 10000;

/** The commands of a device a run sends, in its order: its sequences only send the others again. */
export function runnableCommands(device: Device): DeviceCommand[] {
  return device.commands.map(commandOf).filter((command) => !isMacro(command));
}

export interface RunFailure {
  readonly command: string;
  readonly error: string;
}

/**
 * Sends a list of a device's commands one after another, with a gap between them, for the IR lab
 * and Send all (docs/UI_DESIGN.md 7.5, Tools). The Hub has no batch route, so the app walks the
 * list itself. A command that fails is noted and the run goes on: the point is to see which codes
 * the device answers. Stop ends the run at once, gap included.
 */
export class CommandRun {
  running = $state(false);
  /** Commands sent or failed so far in the last run. */
  done = $state(0);
  total = $state(0);
  /** The command being sent, or waiting for its turn during the gap before it. */
  current = $state<string | null>(null);
  failures = $state.raw<readonly RunFailure[]>([]);
  /** The last run ended with Stop, or because the session ended. */
  stopped = $state(false);

  /** Each run and each Stop take a new number: a run whose number is old stops. */
  private generation = 0;
  private endGap: (() => void) | null = null;

  constructor(private readonly http: Pick<HubHttpClient, 'post'> = appHubHttp) {}

  async start(device: Device, commands: readonly DeviceCommand[], gapMs: number): Promise<void> {
    this.stop();
    const run = ++this.generation;
    const gap = Math.min(Math.max(gapMs, 0), MAX_GAP_MS);
    this.running = true;
    this.stopped = false;
    this.done = 0;
    this.total = commands.length;
    this.failures = [];

    for (const [index, command] of commands.entries()) {
      this.current = command.name;
      if (index > 0) await this.wait(gap);
      if (run !== this.generation) return;
      try {
        await sendDeviceCommand(this.http, device.id, command);
      } catch (error) {
        if (run !== this.generation) return;
        // A session that ended brings the sign-in card: every next send would be refused too.
        if (error instanceof HubError && error.kind === 'unauthorized') {
          this.end(true);
          return;
        }
        this.failures = [...this.failures, { command: command.name, error: errorMessage(error) }];
      }
      if (run !== this.generation) return;
      this.done = index + 1;
    }
    this.end(false);
  }

  /** Ends the run under way at once; the command already on its way to the Hub still goes. */
  stop(): void {
    if (!this.running) return;
    this.generation += 1;
    this.end(true);
  }

  private end(stopped: boolean): void {
    this.running = false;
    this.stopped = stopped;
    this.endGap?.();
  }

  private wait(ms: number): Promise<void> {
    return new Promise((resolve) => {
      const timer = setTimeout(resolve, ms);
      this.endGap = () => {
        clearTimeout(timer);
        resolve();
      };
    });
  }
}
