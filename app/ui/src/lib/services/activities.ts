import { HubError, type HubHttpClient } from './http';
import type {
  ActivitiesResponse,
  Activity,
  ActivityStep,
  ActivityTransitionResponse,
  SleepTimerState,
} from './types';

export type ActivitiesHttp = Pick<HubHttpClient, 'get' | 'post'>;

/** The id the Hub gives the state with no activity running (docs/API.md 4.2). */
export const POWER_OFF_ID = '-1';

/** docs/API.md 4.1. */
export function getActivities(http: ActivitiesHttp): Promise<ActivitiesResponse> {
  return http.get<ActivitiesResponse>('/api/activities');
}

/**
 * docs/API.md 4.3. While a transition runs the Hub queues the request and answers `queued`: the
 * latest request replaces an earlier one.
 */
export function startActivity(
  http: ActivitiesHttp,
  id: string,
): Promise<ActivityTransitionResponse> {
  return http.post<ActivityTransitionResponse>('/api/activity-start', { activity: id });
}

/** docs/API.md 4.4: runs the stop sequence; queued like a start while a transition runs. */
export function powerOff(http: ActivitiesHttp): Promise<ActivityTransitionResponse> {
  return http.post<ActivityTransitionResponse>('/api/activity-stop', {});
}

/**
 * docs/API.md 4.5: drops the steps not sent yet and the queued request. A cancelled start goes
 * back to the activity before it.
 */
export function cancelActivity(http: ActivitiesHttp): Promise<unknown> {
  return http.post('/api/activity-cancel', {});
}

/** A device whose power command is a toggle: Help sends it nothing (docs/API.md 4.11). */
export interface HelpToggleDevice {
  id: string;
  name: string;
  command: string;
}

/** docs/API.md 4.11. */
export interface ActivityHelpResponse {
  success: true;
  activity: string;
  toggleDevices: HelpToggleDevice[];
}

/**
 * docs/API.md 4.11, admin only: sends the running activity's start sequence again, except the
 * power toggles, whose devices the answer lists.
 */
export function resendActivity(http: ActivitiesHttp, id: string): Promise<ActivityHelpResponse> {
  return http.post<ActivityHelpResponse>('/api/activity/help', { activity: id });
}

/**
 * docs/API.md 4.4a: 1 to 240 minutes starts the timer, 0 cancels it. With `activity`, the Hub
 * refuses the start (409) once another activity runs, so a pick made on an old screen never
 * times the wrong one.
 */
export function setSleepTimer(
  http: ActivitiesHttp,
  minutes: number,
  activity: string,
): Promise<SleepTimerState> {
  return http.post<SleepTimerState>('/api/sleep-timer', { minutes, activity });
}

/** The durations the legacy activity bar offered, in minutes. */
export const SLEEP_TIMER_MINUTES = [15, 30, 45, 60, 90, 120, 180, 240] as const;

/**
 * Whole minutes left, rounded up so the last minute reads 1 and not 0, counted from the
 * `remainingS` the Hub sent `elapsedMs` ago: the Hub's `endsAt` is on its own clock.
 */
export function sleepTimerMinutesLeft(remainingS: number, elapsedMs: number): number {
  return Math.max(1, Math.ceil((remainingS - elapsedMs / 1000) / 60));
}

/**
 * The "PowerOff" pseudo-activity older configurations list next to the real ones: it is the off
 * state, which Power Off reaches (the legacy UI left it out the same way).
 */
export function isPowerOffEntry(activity: Pick<Activity, 'id' | 'name'>): boolean {
  return (
    Number(activity.id) === Number(POWER_OFF_ID) ||
    activity.name.toLowerCase().replace(/[\s_-]/g, '') === 'poweroff'
  );
}

/** What `POST /api/activity-save` takes (docs/API.md 4.6): no `id` creates one, no `order` keeps it. */
export type ActivitySaveRequest = Omit<
  Activity,
  'id' | 'order' | 'startSequence' | 'stopSequence'
> & {
  id?: string;
  order?: number;
  startSequence: ActivityStep[];
  stopSequence: ActivityStep[];
};

/** docs/API.md 4.6. The answer has no id: read the list again to find a new activity. */
export async function saveActivity(
  http: ActivitiesHttp,
  activity: ActivitySaveRequest,
): Promise<void> {
  await http.post('/api/activity-save', activity);
}

/**
 * docs/API.md 4.7. The Hub answers `200 {"ok": false}` for an id it does not have, which is no
 * success either.
 */
export async function deleteActivity(http: ActivitiesHttp, id: string): Promise<void> {
  const reply = await http.post<{ ok?: boolean } | undefined>('/api/activity-delete', { id });
  if (reply?.ok !== true) {
    throw new HubError('http', 'The Hub has no such activity', { status: 200, data: reply });
  }
}

/** How long the Hub takes at most per step of a Test Live (docs/API.md 4.8). */
const TEST_DELAY_CAP_MS = 3000;
const TEST_HOLD_CAP_MS = 10000;
/** The Hub stops a Test Live after 300 s; the steps left are not sent. */
const TEST_RUN_CAP_MS = 300000;
/** What the web UIs wait on top of the steps' delays and holds (docs/API.md 4.8). */
const TEST_ANSWER_MS = 12000;

/** A step's delay or hold in milliseconds, cut to `cap`. */
function cappedMs(ms: number | undefined, cap: number): number {
  return Number.isFinite(ms) ? Math.min(Math.max(ms ?? 0, 0), cap) : 0;
}

/** How long to wait for a Test Live answer: the Hub answers once every step ran. */
export function testSequenceTimeoutMs(steps: readonly ActivityStep[]): number {
  const run = steps.reduce(
    (sum, step) =>
      sum + cappedMs(step.delay, TEST_DELAY_CAP_MS) + cappedMs(step.hold, TEST_HOLD_CAP_MS),
    0,
  );
  return TEST_ANSWER_MS + Math.min(run, TEST_RUN_CAP_MS);
}

/**
 * docs/API.md 4.8, Test Live: the Hub sends the steps at once, outside any activity and without
 * saving them, and answers with the number of steps it ran.
 */
export async function testSequence(
  http: ActivitiesHttp,
  steps: readonly ActivityStep[],
): Promise<number> {
  const reply = await http.post<{ executed?: unknown }>(
    '/api/activity-test-sequence',
    { steps },
    { timeoutMs: testSequenceTimeoutMs(steps) },
  );
  return typeof reply.executed === 'number' ? reply.executed : 0;
}
