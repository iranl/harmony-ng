import type { IrReceivedEvent } from '../../../lib/services/types';

/** The signals the capture monitor keeps, newest first: enough to compare a remote's keys. */
export const MAX_SIGNALS = 50;

/** One received signal as the monitor lists it. */
export interface CapturedSignal {
  /** Counts the signals of the screen, so each row keeps its key and its number. */
  readonly number: number;
  /** The measured carrier in kHz; null when the Hub could not measure it. */
  readonly carrierKhz: number | null;
  readonly timings: readonly number[];
  /** The frame's length, its gap to the next frame included. */
  readonly durationMs: number;
}

export function capturedSignal(number: number, event: IrReceivedEvent): CapturedSignal {
  const micros = event.timings.reduce((sum, timing) => sum + Math.abs(timing), 0);
  return {
    number,
    carrierKhz: event.modulation === null ? null : event.modulation / 1000,
    timings: event.timings,
    durationMs: micros / 1000,
  };
}
