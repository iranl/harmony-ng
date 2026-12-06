import type { UpdateStateEvent } from '../../lib/services/types';

/** `update_state`, docs/API.md 10.13d: an update is running. */
export const updateStateRunningFixture = {
  type: 'update_state',
  seq: 59,
  ts: 1762387270,
  updating: true,
  update_state: 'running',
  update_run: '6f1c2b7e-0d4a-4c3e-9b52-1a8e7d3f0c61',
} satisfies UpdateStateEvent;

/** The update failed; `update_error` is present only in this state. */
export const updateStateFailedFixture = {
  type: 'update_state',
  seq: 60,
  ts: 1762387301,
  updating: false,
  update_state: 'failed',
  update_run: '6f1c2b7e-0d4a-4c3e-9b52-1a8e7d3f0c61',
  update_error: '[-] Update refused: no valid release signature. Nothing was changed.',
} satisfies UpdateStateEvent;

/** Installed; `update_target` is present only while `restarting`. */
export const updateStateRestartingFixture = {
  type: 'update_state',
  seq: 61,
  ts: 1762387330,
  updating: true,
  update_state: 'restarting',
  update_run: 'b3d9e4a1-7c2f-4e8b-a650-2f9d1c7e5b08',
  update_target: '2.4.0',
} satisfies UpdateStateEvent;
