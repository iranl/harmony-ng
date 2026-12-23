import type { ActivityHelpDevice, ActivityHelpList } from '../../lib/services/activities';

/** docs/API.md 4.11: a TV that is on but on the wrong input. */
export const helpTvFixture = {
  id: '2001',
  name: 'TV',
  source: 'ha',
  power: { expected: 'on', observed: 'on', kind: 'discrete', needed: false },
  input: { expected: 'HDMI 1', command: 'InputHdmi1', observed: 'HDMI 2', needed: true },
} satisfies ActivityHelpDevice;

/** docs/API.md 4.11: an amplifier with no state source, so nothing is known of it. */
export const helpAmplifierFixture = {
  id: '2002',
  name: 'Amplifier',
  source: 'assumed',
  power: { expected: 'on', observed: null, kind: 'toggle', needed: null },
  input: null,
} satisfies ActivityHelpDevice;

export const activityHelpFixture = {
  activity: '1001',
  name: 'Watch TV',
  running: true,
  devices: [helpTvFixture, helpAmplifierFixture],
} satisfies ActivityHelpList;
