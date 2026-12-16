import type { IrCaptureEvent, IrReceivedEvent } from '../../lib/services/types';

/** `ir_received`, docs/API.md 10.13b. Timings are signed microseconds of one frame. */
export const irReceivedFixture = {
  type: 'ir_received',
  seq: 57,
  ts: 1762387257,
  modulation: 37700,
  timings: [4537, -4518, 505, -505, 505, -1513, 505, -55833],
} satisfies IrReceivedEvent;

export const irReceivedWithoutModulationFixture = {
  type: 'ir_received',
  seq: 58,
  ts: 1762387260,
  modulation: null,
  timings: [9000, -4500, 560, -560],
} satisfies IrReceivedEvent;

/** `ir_capture`, docs/API.md 10.13c. */
export const irCaptureFixture = {
  type: 'ir_capture',
  seq: 59,
  ts: 1762387260,
  ir_capture: true,
} satisfies IrCaptureEvent;

export const irCaptureErrorFixture = {
  type: 'ir_capture',
  seq: 60,
  ts: 1762387270,
  ir_capture: true,
  ir_capture_error: 'IR receiver busy',
} satisfies IrCaptureEvent;

/** `POST /api/capture`, docs/API.md 5.2a: a learned press of one frame. */
export const learnedCodeFixture = {
  ok: true,
  raw: 'F9470P1194S8B4P230S230P230S6A6',
  keycode: 'F9470P1194S8B4P230S230P230S6A6',
  mode: 'raw',
  carrier_hz: 38000,
  pulses: 6,
  duration_us: 24000,
  frames: 1,
};
