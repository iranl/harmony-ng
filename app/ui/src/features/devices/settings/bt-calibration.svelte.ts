import { getBtStatus, reconnectBtHost, type BluetoothHttp } from '../../../lib/services/bluetooth';
import { sendDeviceCommand } from '../../../lib/services/devices';
import type { DeviceCommand } from '../../../lib/services/types';
import { errorMessage } from '../../../lib/util/errors';
import { hostConnected } from '../../settings/bluetooth/bt-model';
import { BT_DELAY_S } from './device-form';

/** How long the measure waits for the host, as the legacy page did; the Hub's reconnect lasts as long. */
export const CALIBRATION_TIMEOUT_MS = 60000;
const POLL_MS = 500;
const TICK_MS = 100;

/**
 * The delay to store for a host that connected after `ms`: the whole seconds it took, rounded up
 * from tenths as the legacy page showed them, and one more to spare, at most the field's maximum.
 */
export function suggestedDelay(ms: number): number {
  return Math.min(BT_DELAY_S.max, Math.max(1, Math.ceil(Math.round(ms / 100) / 10) + 1));
}

export type CalibrationPhase = 'idle' | 'running' | 'done' | 'timeout' | 'failed';

export interface CalibrationRun {
  /** The host the device's keys go to. */
  readonly addr: string;
  /** The command that wakes the device, sent first; none to time the reconnect alone. */
  readonly trigger?: { readonly deviceId: string; readonly command: DeviceCommand };
}

/**
 * Times how long a Bluetooth device takes to accept the Hub after it is woken (docs/UI_INVENTORY.md
 * 7.2.11): it sends the wake command, asks the Hub to reconnect for a minute (docs/API.md 1.9),
 * and reads the Bluetooth status until the host is connected.
 */
export class BtCalibration {
  phase = $state<CalibrationPhase>('idle');
  elapsedMs = $state(0);
  /** Why the trigger could not be sent (the measure still runs), or why the measure failed. */
  error = $state('');

  private run = 0;
  private timers: ReturnType<typeof setInterval>[] = [];

  constructor(private readonly http: BluetoothHttp) {}

  get suggested(): number {
    return suggestedDelay(this.elapsedMs);
  }

  async start({ addr, trigger }: CalibrationRun): Promise<void> {
    this.stop();
    const run = ++this.run;
    this.phase = 'running';
    this.elapsedMs = 0;
    this.error = '';
    if (trigger) {
      try {
        await sendDeviceCommand(this.http, trigger.deviceId, trigger.command);
      } catch (error) {
        if (run === this.run) this.error = errorMessage(error);
      }
      // Stopped while the command was on its way: the reconnect is a real request to the Hub.
      if (run !== this.run) return;
    }
    // The Hub waits the stored delay from the trigger on: the measure starts there too.
    const started = Date.now();
    try {
      await reconnectBtHost(this.http, addr, { duration: CALIBRATION_TIMEOUT_MS / 1000, delay: 0 });
    } catch (error) {
      if (run === this.run) this.finish('failed', errorMessage(error));
      return;
    }
    if (run !== this.run) return;
    this.timers.push(
      setInterval(() => {
        this.elapsedMs = Date.now() - started;
        if (this.elapsedMs >= CALIBRATION_TIMEOUT_MS) this.finish('timeout');
      }, TICK_MS),
      setInterval(() => void this.check(run, addr, started), POLL_MS),
    );
  }

  /** Back to a measure not yet started. */
  reset(): void {
    this.stop();
    this.phase = 'idle';
    this.elapsedMs = 0;
    this.error = '';
  }

  /** Ends a running measure; a result stays. */
  stop(): void {
    this.run += 1;
    for (const timer of this.timers) clearInterval(timer);
    this.timers = [];
    if (this.phase === 'running') this.phase = 'idle';
  }

  private async check(run: number, addr: string, started: number): Promise<void> {
    // A failed read is no answer: the next one may succeed.
    const status = await getBtStatus(this.http).catch(() => null);
    if (run !== this.run || !hostConnected(status, addr)) return;
    this.elapsedMs = Date.now() - started;
    this.finish('done');
  }

  private finish(phase: CalibrationPhase, error = this.error): void {
    this.stop();
    this.phase = phase;
    this.error = error;
  }
}
