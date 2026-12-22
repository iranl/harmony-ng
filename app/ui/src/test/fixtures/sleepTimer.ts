import type { SleepTimerEvent, SleepTimerState } from '../../lib/services/types';

/** `sleep_timer`, docs/API.md 10.13e: a 30 minute timer started for activity `1`. */
export const sleepTimerStartedFixture = {
  type: 'sleep_timer',
  seq: 70,
  ts: 1796029200,
  active: true,
  activity: '1',
  minutes: 30,
  endsAt: 1796031000,
  remainingS: 1800,
  reason: 'started',
} satisfies SleepTimerEvent;

/** The timer expired; the power off follows. */
export const sleepTimerExpiredFixture = {
  type: 'sleep_timer',
  seq: 84,
  ts: 1796031000,
  active: false,
  activity: null,
  minutes: null,
  endsAt: null,
  remainingS: null,
  reason: 'expired',
} satisfies SleepTimerEvent;

/** The state carried by the snapshot (docs/API.md 10.14); no `reason` there. */
export const sleepTimerStateFixture = {
  active: true,
  activity: '1',
  minutes: 30,
  endsAt: 1796031000,
  remainingS: 1800,
} satisfies SleepTimerState;
