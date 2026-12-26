import type { ActivityProgressEvent } from '../../lib/services/types';

/** `activity_progress`, docs/API.md 10.9. */
export const activityProgressFixture = {
  type: 'activity_progress',
  seq: 18,
  ts: 1762387200,
  activity: '1001',
  activityId: '1001',
  state: 'starting',
  stateCode: 1,
  step: 2,
  currentStep: 2,
  total: 6,
  totalSteps: 6,
  desc: 'TV PowerOn',
  stepDesc: 'TV PowerOn',
  result: 'sent',
  elapsedMs: 41,
} satisfies ActivityProgressEvent;
