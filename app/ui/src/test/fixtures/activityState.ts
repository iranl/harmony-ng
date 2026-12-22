import type { ActivityStateEvent } from '../../lib/services/types';

/** `activity_state`, docs/API.md 10.8: an activity is starting. */
export const activityStateFixture = {
  type: 'activity_state',
  seq: 17,
  ts: 1762387200,
  activity: '1001',
  state: 1,
  stateName: 'starting',
  busy: true,
  sending: true,
  queued: null,
} satisfies ActivityStateEvent;

/** The same event once the transition finished. */
export const activityStateRunningFixture = {
  type: 'activity_state',
  seq: 21,
  ts: 1762387210,
  activity: '1001',
  state: 2,
  stateName: 'running',
  busy: false,
  sending: false,
  queued: null,
} satisfies ActivityStateEvent;

export const activityStateIdleFixture = {
  type: 'activity_state',
  seq: 22,
  ts: 1762387220,
  activity: '-1',
  state: 0,
  stateName: 'idle',
  busy: false,
  sending: false,
  queued: null,
} satisfies ActivityStateEvent;
