import type { ActivitiesResponse, Activity } from '../../lib/services/types';

/** One activity with a start and a stop step, docs/API.md 4.1 and 4.6. */
export const activityFixture = {
  id: '1001',
  name: 'Watch TV',
  type: 'Custom',
  icon: 'tv.png',
  order: 1,
  deviceIds: ['2001'],
  startSequence: [
    { id: 0, type: 'Command', deviceId: '2001', command: 'PowerOn', delay: 0, order: 0 },
    { id: 1, type: 'Delay', delay: 1500, order: 1 },
  ],
  stopSequence: [
    { id: 0, type: 'Command', deviceId: '2001', command: 'PowerOff', delay: 0, order: 0 },
  ],
} satisfies Activity;

export const activityWithoutSequenceFixture = {
  id: '1002',
  name: 'Listen to Music',
  type: 'Custom',
  order: 2,
  deviceIds: ['2002'],
  startSequence: [],
  stopSequence: [],
} satisfies Activity;

/** `GET /api/activities`, docs/API.md 4.1. */
export const activitiesFixture = {
  activities: [activityFixture, activityWithoutSequenceFixture],
  currentId: '-1',
  state: 0,
} satisfies ActivitiesResponse;
