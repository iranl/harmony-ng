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

/** docs/API.md 4.3b. */
export interface ActivityRestartResponse {
  success: true;
  activity: string;
  state: 'starting';
}

/**
 * docs/API.md 4.3b (capability `activity_restart`): runs the running activity's start sequence
 * again (its discrete power ons, inputs and steps) without its stop. Not a switch: the activity
 * stays. 409 when it does not run or a transition is under way.
 */
export function restartActivity(
  http: ActivitiesHttp,
  id: string,
): Promise<ActivityRestartResponse> {
  return http.post<ActivityRestartResponse>('/api/activity-restart', { activity: id });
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

/** docs/API.md 4.11. `needed` is null when the device's state cannot tell. */
export interface ActivityHelpDevice {
  id: string;
  name: string;
  /** `assumed` without a state source. */
  source: string;
  power: {
    expected: 'on';
    /** Null without a state source. */
    observed: 'on' | 'off' | 'unknown' | null;
    kind: 'discrete' | 'toggle' | 'always_on' | 'none' | (string & {});
    needed: boolean | null;
  };
  /** Null when the activity selects no input of the device. */
  input: {
    expected: string;
    command: string;
    observed: string | null;
    needed: boolean | null;
  } | null;
}

export interface ActivityHelpList {
  activity: string;
  name: string;
  running: boolean;
  devices: ActivityHelpDevice[];
}

export type ActivityFix = 'power' | 'input';

/** docs/API.md 4.11: what the activity expects of each device, and what its state shows. */
export function getActivityHelp(http: ActivitiesHttp, id: string): Promise<ActivityHelpList> {
  return http.get<ActivityHelpList>(`/api/activity/help?activity=${encodeURIComponent(id)}`);
}

/**
 * docs/API.md 4.11: one fix for one device of the running activity. `power` sends a toggle too,
 * whatever the state says: the user says the device is off.
 */
export function fixActivityDevice(
  http: ActivitiesHttp,
  device: string,
  fix: ActivityFix,
): Promise<{ state: 'started' | 'running' | 'nothing_to_send' | 'sent' }> {
  return http.post('/api/activity/help/fix', { device, fix });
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
/**
 * The gap the Hub waits before each command: the device's `interDeviceDelay` when the device
 * changes, which goes up to 10 s, a shorter key delay when it stays the same.
 */
const TEST_GAP_CAP_MS = 10000;
/** The Hub sends no step after 300 s; the step it started then still runs to its end. */
const TEST_RUN_CAP_MS = 300000;
/** Margin for the request and the signals themselves. */
const TEST_ANSWER_MS = 12000;
/** Step types the Hub only counts, with no gap or delay. */
const NOT_SENT = new Set(['switched', 'activityswitched']);

/** A step's delay or hold in milliseconds, cut to `cap`. */
function cappedMs(ms: number | undefined, cap: number): number {
  return Number.isFinite(ms) ? Math.min(Math.max(ms ?? 0, 0), cap) : 0;
}

/** The longest the Hub can take on one step: its delay, then the gap and the hold of a command. */
function stepMaxMs(step: ActivityStep): number {
  const type = step.type.toLowerCase();
  if (NOT_SENT.has(type)) return 0;
  const delay = cappedMs(step.delay, TEST_DELAY_CAP_MS);
  if (type === 'delay') return delay;
  return delay + TEST_GAP_CAP_MS + cappedMs(step.hold, TEST_HOLD_CAP_MS);
}

/**
 * How long to wait for a Test Live answer. The Hub answers once every step ran, and goes on
 * sending when the request gives up, so the wait is the longest the steps can take, gaps
 * included, not the delays and holds alone: a shorter wait would let a second test start while
 * the Hub still sends the first. The Hub answers as soon as it is done, so a long wait costs
 * nothing on short steps.
 */
export function testSequenceTimeoutMs(steps: readonly ActivityStep[]): number {
  const run = steps.reduce((sum, step) => sum + stepMaxMs(step), 0);
  const lastStepMs = TEST_DELAY_CAP_MS + TEST_GAP_CAP_MS;
  return TEST_ANSWER_MS + Math.min(run, TEST_RUN_CAP_MS + lastStepMs);
}

/**
 * docs/API.md 4.8, Test Live: the Hub sends the steps at once, outside any activity and without
 * saving them, and answers once they ran. Its `executed` is left out: a command with a delay
 * counts twice there, so it is no number of steps to show.
 */
export async function testSequence(
  http: ActivitiesHttp,
  steps: readonly ActivityStep[],
): Promise<void> {
  await http.post(
    '/api/activity-test-sequence',
    { steps },
    {
      timeoutMs: testSequenceTimeoutMs(steps),
    },
  );
}
