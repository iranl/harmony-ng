import type { ButtonEvent } from '../../lib/services/types';

/** `button`, docs/API.md 10.13: a key of an RF remote mapped to a device command. */
export const buttonFixture = {
  type: 'button',
  seq: 22,
  ts: 1762387200,
  slot: 1,
  button: 'VolumeUp',
  action: 'press',
  source: 'remote_rf',
  deviceId: '70321456',
  command: 'VolumeUp',
} satisfies ButtonEvent;

/** The release of the same key. */
export const buttonReleaseFixture = {
  type: 'button',
  seq: 23,
  ts: 1762387201,
  slot: 1,
  button: 'VolumeUp',
  action: 'release',
  source: 'remote_rf',
} satisfies ButtonEvent;

/** A press from `POST /api/button-press`: no slot and no mapped command. */
export const buttonApiFixture = {
  type: 'button',
  seq: 24,
  ts: 1762387210,
  button: 'Home',
  action: 'press',
  source: 'api',
} satisfies ButtonEvent;
