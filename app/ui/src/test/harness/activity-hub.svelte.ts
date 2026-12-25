import { flushSync } from 'svelte';
import { vi } from 'vitest';
import type { ActivitiesHttp } from '../../lib/services/activities';
import { ActivityControl, type ActivityHub } from '../../lib/services/activity-control.svelte';
import type { HubStore } from '../../lib/services/hub.svelte';
import type {
  ActivityProgressEvent,
  ActivityStateCode,
  ActivityStateEvent,
  ConfigFileName,
} from '../../lib/services/types';
import { activitiesFixture } from '../fixtures/activities';
import { snapshotFixture } from '../fixtures/snapshot';

const STATE_NAMES = ['idle', 'starting', 'running', 'stopping'] as const;

export function activityState(
  activity: string,
  state: ActivityStateCode,
  queued: string | null = null,
): ActivityStateEvent {
  const busy = state === 1 || state === 3;
  return {
    type: 'activity_state',
    activity,
    state,
    stateName: STATE_NAMES[state],
    busy,
    sending: busy,
    queued,
  };
}

/** One step frame of a transition to `activity` (docs/API.md 10.9). */
export function stepFrame(
  activity: string,
  step: number,
  total: number,
  desc: string,
  error?: number,
): ActivityProgressEvent {
  const stateCode = activity === '-1' ? 3 : 1;
  return {
    type: 'activity_progress',
    activity,
    activityId: activity,
    state: STATE_NAMES[stateCode],
    stateCode,
    step,
    currentStep: step,
    total,
    totalSteps: total,
    desc,
    stepDesc: desc,
    ...(error === undefined ? {} : { error }),
  };
}

/** The last frame of a transition, with the number of steps that failed. */
export function completedFrame(activity: string, failedSteps = 0): ActivityProgressEvent {
  const stateCode = activity === '-1' ? 0 : 2;
  return {
    ...stepFrame(activity, 0, 0, 'Transition completed'),
    state: STATE_NAMES[stateCode],
    stateCode,
    failedSteps,
  };
}

/**
 * A Hub store double that a test drives by hand, an HTTP double answering the activity routes
 * from the fixtures, and an {@link ActivityControl} on them, started.
 */
export function activityHarness(
  options: { state?: ActivityStateEvent | null; connected?: boolean } = {},
) {
  // `configRevisions` and `deviceStates` too, so a screen test can hand the same store to the
  // inventory and to the screen.
  const hub: ActivityHub & Pick<HubStore, 'configRevisions' | 'deviceStates'> = $state({
    connection: options.connected === false ? 'unreachable' : 'connected',
    snapshot: snapshotFixture,
    activityState: options.state === undefined ? activityState('-1', 0) : options.state,
    activityProgress: null,
    sleepTimer: null,
    sleepTimerAt: 0,
    configChanged: null,
    configRevisions: {},
    deviceStates: {},
    staleFiles: [],
    expectTransition: vi.fn(),
    markFresh: vi.fn((files: readonly ConfigFileName[]) => {
      hub.staleFiles = hub.staleFiles.filter((file) => !files.includes(file));
    }),
  });
  const http = {
    baseUrl: '',
    get: vi.fn(async (path: string): Promise<unknown> => {
      if (path === '/api/activities') return structuredClone(activitiesFixture);
      if (path === '/api/inventory') return { devices: [] };
      throw new Error(`unexpected GET ${path}`);
    }),
    post: vi.fn(async (path: string, body?: unknown): Promise<unknown> => {
      void body;
      if (path === '/api/activity-start') return { success: true, state: 'starting' };
      if (path === '/api/activity-stop') return { success: true, state: 'stopping' };
      if (path === '/api/activity/help')
        return { success: true, activity: '1001', toggleDevices: [] };
      return { success: true };
    }),
  };
  /** The doubles typed as the client they stand for. */
  const client = http as unknown as ActivitiesHttp;
  const control = new ActivityControl(hub, client);
  const stop = control.start();

  /** Sets Hub store fields as its socket would, one event at a time. */
  function push(change: Partial<typeof hub>): void {
    Object.assign(hub, change);
    if (change.sleepTimer) hub.sleepTimerAt = Date.now();
    flushSync();
  }

  return { hub, http, client, control, stop, push };
}
